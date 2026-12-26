# Storage maintenance

`StorageMaintenance` maintains the ordinary Society directory using C++23 and
native filesystem operations. It does not depend on Qt and is exported as
`iiSocietyContainer::Maintenance`. The lower-level `iiFileProvider::Temporary`
component supplies cross-process temporary-file leases.

`SocietyDrive` registers its ordinary source directory when it opens. The first
scan runs asynchronously, then the same process worker scans every five minutes.
Repeated opens of the same root and UUID reuse the registration. All registered
roots share one worker, its registry is bounded to 128 roots, and normal process
shutdown joins the worker. Applications may explicitly call `runOnce()` when an
immediate synchronous report is needed.

```cpp
#include <StorageMaintenance.h>
using iiSocietyContainer::StorageMaintenance;
auto result = StorageMaintenance::runOnce(sourceDirectory, driveUuid);
StorageMaintenance::monitor(sourceDirectory, driveUuid);
```

Each scan requires an absolute native directory whose components are neither
symbolic links nor Windows reparse points. The bounded, complete JSON manifest
must identify `SocietyDrive`, `schemaVersion: 1`, and the expected nonzero UUID.
Duplicate identity keys, invalid JSON, oversized manifests, a changed UUID, and
legacy disk images are rejected. The native root identity and manifest are
checked again before deletion. Maintenance never mounts, restores, migrates, or
copies an old image.

## Temporary file ownership

The scan removes only known SDK temporary namespaces:

- Direct regular files with `.society-import-`, `.society-write-`,
  `.iifile-stage-`, `.society-install-`, or `.society-extract-` prefixes at the
  source root or beneath the nine known storage sections.
- `.society-objects/staging/snapshot-*` directories containing only the owned
  `payload` file, or empty snapshot directories. Unknown children preserve the
  complete directory.
- `.society-sync/transfers/<64 lowercase hex digits>.part` and
  `.society-sync/transfers/provider-<UUID>.part`.
- `.society-sync/uploads/<UUID>` regular files.
- Direct regular `.society-sync/capability-<UUID>` and
  `.society-sync/capability-<UUID>.link` files left by Windows storage capability
  probes. Other capability names and suffixes are preserved. Probe operations
  hold their shared lease on `.society-sync` for their complete lifetime.

Writers hold a shared `TemporaryLease` on the parent for the complete lifetime
of temporary state. Cleanup attempts an exclusive lease on that same parent
before rescanning and deleting. Busy parents are skipped. A resumable transfer
is protected while its owning replica retains its shared lease; an abandoned
unleased transfer is removed at the next scan with no age grace period.

The zero-byte `.iisacc-temporary.lock` sentinel remains stable after first use;
it must not be deleted or rotated, because different processes must lock the
same native file. An empty source with no cleanup candidates creates no lock,
maintenance directory, log, or state file.

Ordinary user `.tmp` and `.log` files, installed model weights, rejected imports,
committed objects, synchronization catalogs, and SQLite `-wal`/`-shm` files are
preserved. A matching symbolic link is also preserved, and its target is never
followed. This cleanup policy is not an object-history pruning policy.

## Finder metadata at owned roots

Maintenance also removes a direct regular `.DS_Store` only at the source root
and the `Models/` root when its first eight bytes are `00 00 00 01 42 75 64 31`
(version 1 followed by `Bud1`). It checks this signature before taking a parent
exclusive lease, rescans under that lease, and verifies the file handle again
before deletion. Text files, other headers, links, and redirected paths are
preserved. `.DS_Store` in `Files/`, the other sections, or nested model/package
directories is preserved. Operating-system event directories are outside this
policy. Finder may regenerate its root metadata; the next scan applies the same
bounded rule.

## Log retention

Only direct regular `*.log` files in the SDK-private directories
`.society-maintenance/logs`, `.society-sync/logs`, and `.society-logs` are subject
to retention. Each directory keeps one newest log by modification time. Ties
keep the lexicographically greatest filename. Other extensions and nested
directories are preserved. Log writers use the same shared parent lease, so an
active log writer defers retention for that parent.

## Standalone CLI

The installed Qt-free tool supports one scan or a long-running watcher:

```sh
iiSocietyContainerMaintenanceTool \
  --root /absolute/path/Society --identifier <drive-uuid> --once
iiSocietyContainerMaintenanceTool \
  --root /absolute/path/Society --identifier <drive-uuid> \
  --watch --interval-seconds 300
```

The watcher immediately scans once and writes one JSON report per interval to
standard output. SIGINT and SIGTERM stop it. An invalid root or scan error emits
the report and exits with status 1; malformed command-line arguments exit with
status 2. `--interval-seconds` accepts 1 through 86400 seconds.

Reports contain removed temporary-file count, removed log-file count, removed
Finder-cache file count (`cacheRemoved`), logical removed bytes, busy parent
count, and error strings. Snapshot directories do not
increment the file count. Logical removed bytes do not measure APFS shared or
compressed allocations.

```json
{"tempRemoved":3,"logsRemoved":2,"cacheRemoved":1,"bytesRemoved":2048,"skippedBusy":1,"errors":[]}
```

An installed native service can use `--watch` to perform the same policy when no
consumer application is running. This is separate from the process-local
monitor, and both use the same cross-process leases.

Society's installed background daemon opens the selected ordinary folder at
startup and refreshes that selection every five minutes, independently of
account sign-in or network ownership. This registers the SDK worker while the
desktop window is closed. Saved legacy images are rejected by `SharedStorage`
before registration. The daemon uses its existing operating-system service and
application permissions. A direct CLI diagnostic prints the JSON report to the
caller without creating persistent scheduler logs.

## Build and verification

Qt-free consumers discover the component and its standalone dependency:

```cmake
find_package(iiSocietyContainer CONFIG REQUIRED COMPONENTS Maintenance)
target_link_libraries(your_tool PRIVATE iiSocietyContainer::Maintenance)
```

The `iiSocietyContainer.maintenance` test verifies immediate cleanup, active
writer and transfer protection, deterministic log retention, ordinary files and
SQLite WAL preservation, strict identity checks, legacy-image rejection,
redirected path preservation, recognized root-only Finder caches and public
namesake preservation, a minimal empty source, and initial/subsequent
periodic scans. Platform compilation and installed consumption are separate
checks from a live operating-system service.
Society's `daemonMaintainsSelectedFolderWithoutAnAccount` integration test
verifies initial cleanup by the actual headless daemon process.

Maintenance requires a canonical `.societycontainer` directory package. A manifest in an ordinary directory does not grant cleanup authority. Legacy disk images remain rejected; neither the selected source nor an arbitrary ancestor can broaden the managed boundary.

Leased private model jobs use `.society-runtime/tmp/.society-model-merge-<UUID>` or `.society-model-package-<UUID>`. Unleased orphan workspaces are removed on the next scan; active jobs hold a shared parent lease. The standard iiLocalDiffusion merge staging name is `.iild-merge-<eight-character tempfile token>` and is checked exactly. Redirected entries preserve a whole orphan workspace. Managed `.society-runtime/logs/` follows the same latest-log retention rule.

## 파일 제공자 임시 스냅샷과 실제 사용량

현재 Society 저장소는 고정 크기 디스크 이미지가 아니라 일반 디렉터리 패키지이다. 실제 저장 장치 공간은 사용자 파일과 모델, 보존된 객체 이력, 동기화 자료 및 작업 중 임시 파일이 사용하는 만큼 필요하다. 운영체제의 논리 크기, 공유·압축 블록과 실제 할당량은 서로 다를 수 있다. 보존된 객체 이력은 임시 캐시가 아니며 이 유지보수에서 축소하거나 삭제하지 않는다.

스냅샷 정리는 기존 `.society-objects/staging/` 외에 `.society-file-provider/`와
고정된 `.society-file-provider/store/`를 검사한다. 저장소 경로를 컨테이너
식별자의 해시로 계산하지 않는다. `snapshot-<숫자>-<숫자>` 형식의 직접
디렉터리만 대상으로 하며, 비어 있거나 직접 일반 파일 `payload` 하나만 포함해야
한다. 다른 항목, 링크, 이전 저장소 디렉터리, SQLite 이력과 알 수 없는 이름은
보존한다. 디렉터리 조회가 실패한 경우에도 해당 스냅샷 전체를 보존한다. 각
부모의 `TemporaryLease` 독점 잠금을 얻지 못하면 진행 중인 스냅샷을 건너뛴다.

일반 모니터는 위 정책을 정기 실행한다. 전체 유지보수를 실행하지 않고 파일 제공자 스냅샷만 정리하려면 같은 저장소 식별 검증과 잠금을 사용하는 `StorageMaintenance::runProviderSnapshotsOnce()` 또는 `iiSocietyContainerMaintenanceTool --root <절대 경로> --identifier <UUID> --once --provider-snapshots-only`를 사용한다. 이 단독 실행은 다른 캐시·로그·전송물을 정리하지 않는다. 보고된 `bytesRemoved`는 제거한 파일의 논리 크기이며 실제 디스크에서 반환된 공간의 보장은 아니다.

`iiSocietyContainer.maintenance`는 현재 저장소와 이전 위치, 잠금 충돌, 다른 UUID, 알 수 없는 이름과 자식, 심볼릭 링크 및 객체 이력 보존을 확인한다. `iiSocietyContainer.maintenance_cli`는 단독 정리에서 다른 유지보수 대상을 보존하는지 검사한다. 두 검사는 `resources/test-workspaces/`의 격리된 임시 데이터만 사용한다.

Python 소비자는 설치된 `storage_maintenance.StorageMaintenance`의 `cleanup_provider_snapshots(root, identifier)`를 사용할 수 있다. 이 인터페이스는 네이티브 도구를 호출하므로 같은 식별자와 잠금 정책을 적용하며, 실행 실패나 오류 보고서를 `StorageMaintenanceError`로 전달한다. 다른 Python 저장소 구현이나 별도 정리 정책은 만들지 않는다.

## 감시 등록과 출력의 개별 실패

- `StorageMaintenance::tryMonitor`는 `active`, `maintenanceOnly`, `unavailable` 중 하나를 반환한다. 각각 정기 정리와 미리보기 감시 등록, 정기 정리만 등록, 정기 정리 등록 실패를 뜻한다. 이 값은 호출 시점의 등록 상태이다. 각 정리 결과가 필요하면 `runOnce`의 보고서를 사용한다.
- 미리보기 감시 한도에 도달해도 정리 일정은 유지된다. 여유가 생기면 같은 경로와 식별자로 다시 등록해 미리보기 감시를 복구할 수 있다. 기존 `monitor` 진입점도 이 동작을 따르며 라이브러리는 호스트의 진단 스트림에 직접 기록하지 않는다.
- 데스크톱 도구는 iiSDKCore의 [출력 스트림 API](../../iiSDKCore/docs/io.md)를 사용한다. `--watch`의 보고서 수신자가 연결을 닫아도 다음 주기에 새 정리를 진행한다. 이전 보고서 전송이나 같은 정리를 즉시 반복하지 않는다. 경로·식별자 검증 오류와 정리 자체의 오류는 기존처럼 종료 코드 1을 반환한다. `--once`에서 보고서 출력에 실패하면 코드 1, 인수 오류는 코드 2이다.
- `iiSocietyContainer.maintenance`는 미리보기 감시 한도를 채운 상태에서 정리와 재등록을 확인한다. `iiSocietyContainer.maintenance_cli`는 임시 컨테이너에서 첫 보고서를 읽기 전에 파이프를 닫고 다음 주기의 파일 정리와 종료 신호 처리를 확인한다.

---
수정: Codex (GPT-6) · 2026-12-26 02:30 KST · 정리 감시와 미리보기 접수 상태, 출력 단절 후의 정리 주기 및 종료 조건을 기록한다.

## 작성·변경 기록

- 변경: Codex | 2026-12-26T02:30:52+09:00 | 정리 감시와 미리보기 접수 상태, 출력 단절 후의 정리 주기 및 종료 조건을 기록한다.
