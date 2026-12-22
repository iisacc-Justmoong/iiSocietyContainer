# 실제 저장·검색과 iiFileProvider 연동

휴지통 최종 삭제가 이력 삭제의 첫 트랜잭션에서 실패하면 선택한 원본과 관련
문서는 휴지통의 원래 위치로 되돌린다. 여러 데이터베이스와 파일시스템 사이에
전역 트랜잭션이 없으므로 프로세스 중단 및 일부 기록이 이미 삭제된 뒤의 오류는
별도의 복구가 필요할 수 있다.

## 저장 계약

### 파일과 내부 메타데이터의 조작 단위

사용자에게 선택되는 대상은 원본 파일 또는 패키지이며, iiFileProvider의
분류 문서, 내부 미리보기와 모델에 속한 부속 파일의 메타데이터는 그
대상에 연결된 내부 구성원이다. 일반 `.json` 자원이나 워크플로는 이 규칙만으로
숨기지 않는다. `StorageDirectoryModel`과 `StorageModelCatalog`는 로컬·복제본 및
이전 목록 캐시에서도 공급자 내부 파일을 표시하지 않는다. GUI와 에이전트 소비자는
`FileOperations`에 원본 경로를 전달하며, 내부 파일을 독립적으로 열거나 복사·이름 변경·
삭제할 수 없다.

새 파일의 분류 JSON은 파일이 속한 디렉터리의 `<파일>.iisacc.json`에 둔다.
컨테이너의 SQLite 색인은 이 문서의 상대 주소만 저장한다. 문서는 고유 파일 ID와
네이티브 파일 식별자에 연결되며 동일한 해시를 가진 파일도 별개의 자원이다.
이전 릴리스가 보관한 비공개 분류 및 객체 이력은 소유자와 판본을 검증하며 유지한다.
파일이 외부에서 다른 네이티브 파일로 교체되면 이전 소유자를 새 파일에 붙이지
않고 추적 상태를 `stale`로 반환한다.
기존 인접 문서의 소유권이 불명확하면 자동으로 가져오거나 덮어쓰지 않는다.
고정 저장소가 없고 이전 공급자 이력이 발견되면 기록·파일 조작·재조정을
중단한다. 모든 구버전 프로세스를 중지하고 이력을 오프라인 이전한 뒤 재개한다.

`FileCatalog`가 비공개 경로에 보관하는 `.iisacc.json` 분류 문서는
`.society-runtime/classifications` 아래에 있다. 새 파일의 위 인접 문서와는
저장 위치와 소유 경로가 다르다. 모델이 가져온 `.model.json` 및 `.civitai.info`와
패키지 내부의 설정은 기존 모델 형식의 부속 데이터이므로 이 저장소로 이전하지
않는다. 기존 iiSocietyHelper 복제 프로토콜은 `.society-runtime`을 전송하지
않으므로 비공개 분류 문서의 오프라인 복제본 전파는 지원되지 않는다. 공개 섹션의
인접 문서는 복제 색인 대상이지만, 수신 기기에서 로컬 색인과 파일 식별자를
복구해 분류 정보를 사용할 수 있는지는 별도로 검증해야 한다. 원격 직접 조회는
호스트의 `fileInformation`으로 현재 분류 정보를 요청할 수 있다.

macOS에서 iiFileProvider의 Objects·Catalog·Temporary가 공유 라이브러리로 빌드된
경우 FileTree가 기존 소비자에게 해당 심볼을 다시 내보낸다. 기존 정적 구성의 소비자가
SDK 교체 후에도 해당 의존성을 해석하도록 하며, `reexport_*` 테스트가 로드 명령을 검사한다.

SDK 내부 `AssetObject`는 일반 파일과 모델의 조작 구성원 및 목적지 충돌을 공통으로
계획한다. `FileOperations`의 복사·복제·이동·이름 변경·휴지통·복원·영구 삭제와
`ModelStore`의 모델 이동은 이 계획을 사용한다. 기존 목적지의 원본이나 남아 있는
다른 메타데이터는 덮어쓰거나 새 자원에 임의로 연결하지 않는다. 정상 이동에서
원본 자원 ID는 유지되고, 복제된 작업 객체는 기존 복제 계약에 따른 별도 ID를 갖는다.
파일시스템과 색인은 하나의 트랜잭션이 아니므로 중단이나 외부 동시 수정 뒤에는
실제 파일과 오류를 보존하고 재조정한다. 이 계약은 다중 파일의 전원 손실에 대한
원자적 커밋을 보장하지 않는다.

`FileRepository`는 Qt 없는 C++23 저장 관리 객체이다. `iiSocietyContainer::FileTree` 컴포넌트에 포함되며 `iiFileProvider::Objects`, `Catalog`, `Native`를 사용한다. Qt GUI·계정·네트워크 모듈을 참조하지 않는다. `SharedStorage::fileRepository()`는 준비된 컨테이너의 UUID와 아홉 섹션을 전달하고, 작업 중에도 드라이브가 바뀌지 않았는지 확인한다.

관리 대상 온톨로지 속성 이름은 동적 수명 종료자가 없는 `constexpr` 목록으로 판별한다.
관찰 검사 중 프로세스의 정적 객체 종료와 원본 수집 워커가 겹치면서 기존 정적
`std::set` 탐색에서 비정상 종료된 기록을 분석한 수정이다. 이 변경은 해당 목록의
수명 충돌을 없애며, 호스트는 여전히 분리된 저장소 작업을 최종 종료 전에 회수해야 한다.
파일 저장소 검사는 관리·비관리 속성을 컴파일 시점과 실행 시점에 확인한다.

사용자 파일 작업은 같은 컨테이너의 백그라운드 수집보다 우선한다. 기록자는 저장소
잠금을 기다리는 동안 우선 요청을 유지하고, `reconcile()`은 파일 단위의 취소 가능한
수집을 중단한 뒤 사용자의 작업이 끝나면 해당 항목을 다시 확인한다. `tryBackgroundOperation()`은
같은 협력 계약을 다른 SDK 백그라운드 작업에도 제공한다. 콜백은 전달받은 취소 토큰을
확인하고, 중단 전 완료한 변경은 일관되게 보존해야 한다. 협력하지 않는 외부 프로세스,
취소할 수 없는 운영체제 파일 호출 또는 이미 끝난 네이티브 파일 조작을 강제로 중단하는
기능은 아니다. 변경된 경로와 삭제 후보는 기존 식별자·판본과 실제 파일을 다시 확인한다.
기존 쓰기용 저장소는 SQLite를 열기 전부터 대화형 작업 또는 사용자 작업의 우선 요청을 알린다.
새 저장소는 먼저 빈 패키지를 초기화하며, 알 수 없는 비어 있지 않은 패키지는 변경하지 않는다.
백그라운드 수집은 `FileRepository::Intent::Background`를 사용해 자신의 열기 요청이
사용자 작업을 가장하지 않도록 한다.
미러와 동기화 관리자가 동시에 수집을 요청해도 컨테이너마다 전체 수집은 한 번에 하나만
실행된다. 다른 수집은 쓰기 잠금을 점유하지 않고 취소 가능한 상태로 기다린다.
사용자가 명시적으로 요청한 긴 내용 관찰은 `tryUserJobOperation()`과 `recordFileForUserJob()`을
사용해 일반 백그라운드 수집보다 먼저 진행하고, 다른 대화형 파일 편집이 도착하면
다시 양보한다. 중단된 원본 수집은 안전한 임시 데이터를 정리하고 재검증 후 재시도한다.

공개 섹션의 파일은 기존 네이티브 파일 그대로 유지한다. 관리 저장소는 각
컨테이너의 고정 경로 `.society-file-provider/store/objects.sqlite3`을 사용한다.
경로는 컨테이너 식별자와 무관하며, `FileRepository::packagePath(root)`로 얻는다.
기존 두 인자 호출은 바이너리 호환을 위해 같은 경로를 반환한다. 미러가 새 호스트
식별자를 채택하더라도 기존 기기 로컬 저장소 식별자를 사용해 이력을 유지한다.
이전 저장소가 있고 고정 경로가 없다면 빈 저장소를 자동 생성하지 않는다. 이전 DB와
WAL의 소유자와 사용 상태를 확인한 명시적 이전이 필요하며 이전 이력은 보존한다.
열린 SQLite DB나 WAL을 이동하지 않는다. 각 섹션의
`.iisacc-file-provider/catalog.sqlite3`에는 검색용 분류 인덱스가 있다. 백업 시
기록자를 중지하고 컨테이너 전체를 일관되게 보관해야 한다.

이전 해시 이름의 저장소 하나를 고정 경로로 옮길 때는 모든 구버전 앱과
데몬의 파일 접근을 먼저 완전히 종료한 뒤 `migrateLegacyPackage`를 명시적으로
호출한다. 현재 대상과 기존 저장소 소유자가 일치하는지, 대상 고정 경로가 비어
있는지, 협력 작업의 잠금이 해제되었는지 확인하고 디렉터리를 덮어쓰기 없이
같은 파일시스템에서 한 번에 이름 변경한다. DB 본문과 기존 이력은 복사하거나
수정하지 않는다. 읽기 전용 연결에 필요한 빈 WAL이나 SHM이 없으면 SQLite의
query-only 연결로 이 재생성 가능한 보조 파일을 준비한다. 별도로 남은 루트 DB와
다른 이력 디렉터리는 건드리지 않는다. 루트 DB만 남은 구형 컨테이너는 이 도구로
자동 이전하지 않으며 빈 고정 저장소도 만들지 않는다.
잠금은 이전 코드의 유휴 읽기 연결까지 확인하지 못하므로 사용 중인 앱을
종료하는 절차를 대신하지 않는다. 전환 실패 시 원래 경로와 충돌 대상은 보존한다.
CLI `iiSocietyContainerDriveTool provider-migrate <컨테이너> <이전 디렉터리 이름>
--offline`과 Python `ProviderLayout.migrate_legacy(..., offline=True)`는 같은 네이티브
검사를 사용한다. `--offline`은 호출자가 모든 구버전 프로세스를 종료했다는
운영 전제이며 프로세스를 자동으로 종료하거나 부재를 증명하지 않는다. 비어 있지
않은 WAL이나 롤백 저널은 자동으로 체크포인트하지 않고 이전을 거부한다.
이미 호스트 식별자를 채택한 구버전 패키지에서 저장소 소유자가 현재의 기기 로컬
식별자와 다르면 이전을 거부한다. 이 경우 어떤 이력을 선택하고 연결할지 확인하기
전에는 저장소 식별자를 임의로 바꾸거나 별도의 빈 저장소를 만들지 않는다.

### 파일 기록 및 삭제 계약

`recordFile()`과 `recordFileForUserJob()`은 선택한 새 파일에 디렉터리 소유
메타데이터를 만들고 본문을 객체 저장소에 복제하지 않는다. 해시는 `indexAsset()`이
파일을 제한된 버퍼로 읽어 계산하며 문서에만 기록한다. 기존 파일의 검증된 레거시
분류는 그 카탈로그의 소유자로 남는다. `FileRepository::observe()`는 이전 객체의
현재 바이트가 이미 기록된 내용과 일치할 때만 메타데이터를 갱신하며, 새 파일이나
바뀐 본문의 스냅샷 생성은 거부한다. `captureTree()`도 내용 캡처를 거부한다.

백그라운드 `reconcile()`은 기존 카탈로그의 확인된 항목과 기록만 재조정하며 새
본문이나 새 레거시 카탈로그 항목을 수집하지 않는다. 원래 파일이 없는 과거
스냅샷과 대상이 아닌 이력은 보존한다. 휴지통 이동은 기록을 유지한다. 최종 삭제는
선택한 파일과 문서를 제거하고, 소유자·판본이 확인된 경우 해당 객체와 RAW 이력,
전용 데이터 블록, 카탈로그 분류 및 entitlement를 정리한다. 다른 객체가 참조하는
블록과 확인할 수 없는 과거 기록은 보존한다.

저장된 의미 디렉터리가 삭제 대상을 직접 참조하면 삭제 전에 충돌을 보고한다.
파일과 여러 데이터베이스는 하나의 트랜잭션이 아니다. 삭제 중 후속 작업이
실패하면 오류와 휴지통 복구 기록을 남기지만 이미 제거한 파일이나 이력을 자동으로
복원하지는 못한다. SQLite의 삭제된 페이지는 재사용되며 운영체제의 디스크 공간이
즉시 줄거나 파일시스템 스냅샷에서 바이트가 지워지는 것을 보장하지 않는다.

## 실제 경로

- `FileOperations`는 같은 볼륨의 이름 변경, 이동, 복제, 휴지통과 복원에서
  디렉터리 문서와 모델 부속 파일의 소유권을 함께 처리한다. 복제본은 새로운 ID를 받는다.
- 분류된 파일의 볼륨 간 휴지통 이동·복원은 새 네이티브 식별자를 안전하게 재연결하는
  처리가 아직 없어 원본을 변경하기 전에 오류로 중단한다.
- `SharedStorage::publishGeneratedImage()`와 명시적 기록은 파일 본문을 보관하지 않는다.
  `reconcileFiles()`와 기록 API는 취소 토큰을 받으며 발행된 공개 파일은 보존한다.
- `fileInformation()`과 `fileTracking()`은 선택한 파일의 현재 문서와 네이티브
  식별자를 확인한다. 기존 기록의 해시를 변경된 현재 파일의 해시로 표시하지 않는다.

파일시스템과 색인 사이에 단일 OS 트랜잭션은 없다. 외부의 비협조적 변경이나
중단으로 소유자가 충돌하면 임의로 병합하지 않고 오류를 반환한다.

## 선택 파일의 디렉터리 메타데이터 조회

조회는 컨테이너의 경로 전용 색인에서 주소를 찾고 파일 옆 문서를 그때 읽는다.
문서가 없거나 네이티브 소유자가 다르면 충돌로 처리한다. 현재 해시만 반환하며
변경된 파일의 이전 해시는 `stale`, 아직 계산하지 않은 해시는 `pending`이다.
조회 자체는 파일 본문을 읽거나 새 색인을 만들지 않는다.

`searchFiles()`의 일반 검색은 이전 카탈로그와 디렉터리 메타데이터를 함께 검색한다.
후자는 주소를 제한된 페이지로 순회하고 해당 문서를 읽으며 본문을 색인하지 않는다.
페이지 커서는 필터에 연결되지만 디렉터리 색인의 변경을 고정하는 스냅샷은 아니다.
의미 관계 검색은 기존 온톨로지의 기록에 한정된다. 레거시 카탈로그와 새 문서의
병행 소유권이 확인되면 자동 병합하지 않는다.

## 온톨로지와 검색

### 파일 자원의 식별과 관계

기존 ObjectStore 기록은 편집본 키를 자원 ID로 사용하며 과거의 원본과 내용
판본을 조회할 수 있다. 디렉터리 소유의 새 파일은 독립적인 `fileKey`를 사용하며
그 ID가 RAW 원본이나 저장된 내용 판본의 존재를 뜻하지 않는다. 해시가 같다는
이유로 다른 파일을 합치지 않는다.

`FileRepository::resource(path)`는 자원 ID, 컨테이너 ID, 현재 내용 판본과
판본 ID 목록, 논리 위치와 로컬 locator, 내용·최초 원본·Entitlement SHA-256 및 객체 기록
검증 키, Job ID, Entitlement JSON, 복제본·게시 관계와 사용자 키·값을 반환한다.
위치는 마지막으로 기록한 로컬 관찰이며 현재의 접근 권한이나 원격 보존을
보장하지 않는다. 조회 시 파일의 존재와 권한을 다시 확인해야 한다.
`SharedStorage::fileTracking()`의 `resource`와 `fileInformation()`의
`managed.resource`에도 같은 자원 정보를 노출한다. Catalog 전용 파일은 기록된 판본이 없는 작업 사본으로 표시하고 아직 등록되지 않은 파일은 `pending`이다.

기존 객체 저장소 자원의 기본 Entitlement는 `{"schemaVersion":1,"status":"unassigned","grants":[]}`이다.
이는 권한을 부여하거나 인증을 증명하지 않는다. JSON 객체를 `setEntitlement()`로
교체할 수 있으며 유효하지 않은 JSON, 중복 키, 64 KiB 초과 문서는 거절한다.
JSON 정본은 객체 온톨로지에 기록되고, 별도 `.society-file-provider/store/
entitlements/<객체 키 해시>.json` 파일도 iiFileProvider를 통해 생성된다.
`resource()`의 `entitlementFileStatus`는 `ready`, `missing`, `conflict`,
`unavailable`을 구분한다. 파일이 없으면 다음 수집에서 정본으로 복구한다.
외부에서 다른 내용으로 변경했다면 덮어쓰지 않고 충돌로 남긴다. 수정은 기존
파일 내용 비교 후 교체하고, 인덱스 갱신에 실패하면 비교 복구를 시도한다.
파일과 SQLite 사이에 단일 OS 트랜잭션은 없으므로 중단·동시 외부 쓰기 후에는
상태를 확인하고 충돌을 명시적으로 해결해야 한다. 자격 증명이나 비밀은 문서에
넣지 않는다. `exportEntitlement()`는 존재하지 않는 지정 `.json` 파일로 내보내며
기존 파일을 덮어쓰지 않는다.

기본 `society:intake:<work-session-key>` Job ID는 영속 작업 세션에 연결되는
수집 배치 상관 ID이다. 호스트가 `FileRepositoryContext::work.attributes["jobId"]`를
전달하면 그 ID도 연결된다. 이것은 범용 Job 실행기, 성공·실패 상태, 원격 작업
복구가 이미 구현되었다는 뜻이 아니다.

`setReplica()`와 `setPublication()`은 호출자가 명시한 ID·대상 내용 판본·locator를
저장하고 ID를 색인한다. 기존 관계를 새 판본으로 자동 변경하지 않는다. 이 값은
호스트의 선언이며 실제 사본 존재·무결성·게시 상태를 검증하지 않는다. 선언이
없으면 목록은 비어 있으며 임의의 원격 사본이나 게시물을 생성하지 않는다.
`setResourceAttribute()`와 `findResourceAttribute()`는 사용자 키·값을 정확히
일치시켜 색인한다. 속성, 복제본 및 게시 관계는 각각 자원당 최대 128개이다.
`society:resourceId`, `society:containerId`, `society:contentRevision`,
`society:contentSha256`, `society:originalSha256`, `society:location`,
`society:entitlementSha256`, `society:jobId`, `society:replicaId`, `society:publicationId`도 온톨로지 조건으로
조회할 수 있다. `FileRepository`의 분류 및 자원 속성 검색은 실제 파일의 존재와 Catalog가 기록한 물리 식별자가 현재 경로와 일치하는지 다시 확인한다.
검증이 실패한 행은 제외하므로 페이지가 요청 수보다 적어도 다음 cursor가 있을 수 있다. 검색 결과는 고정된 파일 핸들이 아니며 전역적인 파일 시스템 트랜잭션이나 권한 판정을 제공하지 않는다.
Society의 `SharedStorage::searchFiles()`에서도
`{"resourceAttribute":{"key":"workflow:campaign","value":"aurora"}}`와
기존 `limit`·`cursor`로 같은 속성을 검색한다. 다른 검색 모드와 혼합하지 않는다.

```cpp
// 이 예시는 이미 기록되고 현재 소유권이 확인된 레거시 파일에 적용된다.
auto file = repository.lookup("files/cover.png");
if (!file || !repository.ownsResidentFile(file->path)) return;
auto resource = repository.resource(file->path);
repository.setResourceAttribute(file->path, "workflow:campaign", "aurora");
auto page = repository.findResourceAttribute("workflow:campaign", "aurora");
repository.setReplica(file->path, {"replica-id", resource->contentRevision, "device:locator"});
repository.exportEntitlement(file->path, "/selected/destination/Entitlement.json");
```

이 관계 API는 이미 객체 저장소에 기록된 레거시 파일에 적용된다. 새 디렉터리
메타데이터 파일은 별도의 파일 ID와 현재 해시를 제공한다.
링크·숨김 관리 문서와 `.iiproject` 패키지 내부는 기존 안전·소유권 경계에 따라
수집하지 않는다. 패키지 내부와 별도 저장소에 대한 전역 자원 전환은 이 API가
보장하지 않는다.

예약 클래스는 `society:File`, `society:Raw`이다. 편집본에는 `society:original`, `catalogKey`, `section`, `name`, `title`, `keyword`, `rating`, `color`, `collection`, `mediaType` 속성이 투영된다. 사용자 클래스·엔터티·관계·가상 폴더는 동일한 `OntologyFileSystem`에 저장한다. 사용자 속성을 정기 투영이 제거하지 않는다. 각 투영은 DB 트랜잭션 단위로 기록되며, 매우 많은 분류 항목은 최대 256개 변경씩 나누어 반영한다.

`SharedStorage::searchFiles(request)`는 공개 파일을 전체 순회하지 않고 Provider 인덱스를 조회한다. 응답의 경로는 `files/brief.txt`와 같은 논리 경로이다.

```cpp
auto storage = iiSocietyContainer::SharedStorage::open(containerPath);
QString error;
auto page = storage->searchFiles({
    {"section", "files"}, {"text", "campaign"},
    {"keywords", QJsonArray{"approved"}}, {"minimumRating", 4}, {"limit", 256}
}, &error);
auto semantic = storage->searchFiles({{"classKey", "ProjectAsset"}, {"limit", 256}}, &error);
auto folder = storage->searchFiles({{"directory", "Projects/Launch"}}, &error);
```

일반 검색은 제목·이름·설명·키워드·사용자 필드의 Unicode 단어 접두사를 AND 조건으로 검색한다. `keywords`, `collections`, `color`, `minimumRating`, `fields`, `pathPrefix`를 함께 사용할 수 있다. 온톨로지 모드는 `classKey`와 `conditions` 배열의 명시적 타입 조건을 사용한다. 저장된 `directory`는 자체 쿼리를 사용하므로 추가 쿼리와 혼합하지 않는다. 한 번에 최대 1,024개이며 `next`를 다음 요청의 `cursor`에 전달한다. 카운터는 정확한 십진 문자열이다. 인덱스/그래프 변경으로 cursor가 만료되면 첫 페이지부터 다시 요청한다.

```json
{"classKey":"society:File","conditions":[
  {"property":"society:keyword","equals":{"kind":"text","value":"approved"}}
]}
```

RAW 내부 경로와 삭제된 편집본은 공개 검색에서 제외한다. `FileRepository::search`는 Catalog의 현재 경로와 물리 식별자를 확인하고, `findResourceAttribute`는 관리 객체도 확인한다. 다른 파일이 같은 경로를 점유하면 이전 분류와 속성을 새 파일의 검색 결과로 표시하지 않는다. 검증 후 외부 작성자가 파일을 다시 교체할 수 있으므로 검색 이후 파일을 여는 작업은 별도 신원 검사가 필요하다. 파일 payload와 미리보기 디코딩은 검색 결과 수집에 사용하지 않는다. 온톨로지 원시 질의는 기록된 관계 검색이며 이 두 Repository 검색의 파일 신원 확인을 대신하지 않고, RDF/OWL/SPARQL 엔진이나 OS 커널 마운트가 아니다.

## 동시성 및 검증

자원 속성 정의는 저장소 작업자 인스턴스에서 최초 수집 시 확인하고 이후
재사용한다. 각 온톨로지 쓰기는 여전히 정의와 버전을 검증한다.

객체/분류 DB는 WAL과 낙관적 버전 검사를 사용한다. Repository 작업자는 Provider의 프로세스 간 배타 lease로 등록·이동·삭제를 직렬화한다. 읽기 전용 소유자는 저장 상태를 생성하거나 스키마를 변경하지 않는다. 변경 없는 관찰은 새 파일 버전·세션·온톨로지 버전을 만들지 않으며 분류 인덱스 cursor도 유지한다.

`FileRepository::withExclusiveOperation(work, stop)`은 네이티브 파일 이동과 그에 따른 `relocated()` 등 Repository 작업을 같은 프로세스 간 lease 안에서 순서대로 실행한다. 같은 Repository 인스턴스의 중첩 작업은 잠금을 다시 요구하지 않는다. 잠금 획득 대기 중에는 `stop_token`으로 취소할 수 있으며, 획득 제한에 도달하면 호출자에게 경합 오류를 돌려준다. 콜백에 들어간 뒤에는 호출자가 파일 게시·인덱스 갱신을 안전하게 마쳐야 한다. 이 API는 파일 시스템과 DB의 원자적 트랜잭션이나 중단 시 자동 롤백이 아니다. 오류·중단으로 부분 적용이 남으면 실제 파일과 기록을 보존하고 reconciliation 등으로 확인해야 한다.

전체 재조정은 파일 부재를 발견해도 같은 lease를 얻은 뒤 객체의 현재 경로·판본과 실제 파일 부재를 다시 확인하고 tombstone을 기록한다. 따라서 협조적인 이동이 이전 경로를 없애고 새 경로를 게시하는 사이, 오래된 스캔이 이동한 객체를 삭제 처리하지 않는다. 기다리는 삭제 정리도 취소할 수 있다. 이 계약은 Repository lease를 사용하지 않는 외부 파일 작성자까지 직렬화하지 않는다.

`tests/file_repository.cpp`는 RAW·바이트 diff·메타데이터·세션·FTS·가상 폴더·이동·삭제·링크·취소·재열기와 자원·Entitlement·관계 색인, 기존 객체의 비파괴 수집을 검증한다. 같은 경로가 다른 파일로 교체된 경우 읽기 전용·쓰기 소유자 모두 이전 분류와 속성을 검색에서 제외하고 원래 파일을 되돌리면 결과를 복구하는지도 확인한다. `tests/file_repository_locking.cpp`는 배타 콜백의 중첩·예외·취소와 재조정의 경합·취소를 검사한다. `tests/managed_storage.cpp`는 실제 `FileOperations`와 `SharedStorage`의 저장/검색 경로를 검증한다. `tests/native_consumer/resource.cpp`는 설치 패키지의 자원 API와 경로 점유자 교체 시의 검색 보호를 검사한다. `tests/dashboard.cpp`는 파일명에 없는 메타데이터와 온톨로지 조건이 Dashboard 결과를 결정하는지 확인한다. 파일 작업과 관리 저장소 검사의 임시 컨테이너는 `resources/test-workspaces`에서 생성하고 종료 시 정리한다.

Repository 및 SharedStorage 검사는 전체 재조정이 새 파일이나 기존 기록 파일의
편집을 자동 보관하지 않으면서 Catalog 검색을 유지하는지도 확인한다.
`iiSocietyContainerManagedStorageTests --intake-policy-only`는 이 SharedStorage
경계와 오래된 판본 표시만 격리하여 검사한다. 동시성 검사는 명시적 대형 파일
기록이 전경 작업에 로킹을 양보하는지와 양보 후 이동이 완료되는지를 구분한다.

검사에서 `OutputFile`로 새 테스트 입력을 만든 경우 Provider의 비동기 표시 메타데이터 작업이 끝난 뒤 수집한다. 수집 중 변경된 원본을 거절하는 실제 안전 검사는 그대로 유지한다.

## 프로젝트 패키지 경계

일반 파일의 레거시 이력과 의미 인덱스를 관리하는 `FileRepository`는 `.iiproject` 디렉터리를 재귀 탐색하지 않는다. 패키지 안의 manifest, 리비전과 에셋을 개별 파일로 `observe`하거나 그 내부를 `captureTree`로 수집하는 요청도 거부한다. 같은 확장자의 일반 파일은 디렉터리 패키지로 취급하지 않는다. 이 규칙은 기존 기록을 지우지 않으며 프로젝트 패키지 자체의 등록은 앱이 해당 섹션의 iiFileProvider Catalog에서 수행한다. 프로젝트 정본과 그 자체의 리비전·리소스는 iiProjectManager와 패키지 제공자가 다룬다. 이는 임의의 다른 디렉터리를 건너뛰거나 일반 파일을 삭제하는 기능이 아니다.

## 메타데이터 이력과 외부 삭제

새 디렉터리 소유 파일의 확정 판본은 `.iisacc-file-provider/metadata-history.sqlite3`에
메타데이터 문서로만 보관한다. 파일 본문과 본문 청크는 기록하지 않는다. 기존에
이력이 없는 파일은 현재 관찰된 문서부터 이력이 시작되며 이전 판본을 재구성하지
않는다. `FileRepository::objects()`는 쓰기 가능한 Repository에서도 레거시 조회용
읽기 전용 객체 저장소를 반환한다.

로컬 소유 드라이브의 `reconcileFiles()`는 기존 재조정에 더해 섹션 전체와 문서의
네이티브 소유자를 확인한다. 디렉터리 소유 파일의 유일한 이동이 확인되면 이력도
옮기고, 파일이 없음이 확인되면 인접 문서와 경로 색인 및 해당 이력을 정리한다. 탐색 불완료,
누락된 섹션, 취소, 소유권 충돌 또는 예전 항목의 소유자 증거 부족은 오류로 남긴다.
복제본의 일시적 부재는 호스트의 삭제로 해석하지 않는다. 일반 파일 이동·삭제에
참여하지 않는 외부 작성자와 네이티브 파일 및 여러 DB를 단일 트랜잭션으로 묶지는
못한다.

휴지통 최종 삭제에서 메타데이터 문서와 경로를 먼저 분리해도 이력은 남긴다. 실제
선택 파일의 제거가 끝난 뒤 모든 판본을 다시 확인하여 해당 이력들을 함께 정리한다.
파일 제거 전 실패해 원래 파일을 되돌릴 수 있으면 메타데이터와 이전 이력도 복원한다.
파일시스템 작업과 DB 정리 사이의 중단은 별도 확인이 필요하다.

이 규칙은 이미 만들어진 레거시 객체 DB의 파일 본문을 자동 변환하거나 제거하지
않는다. 위 `provider-migrate`는 기존 DB를 그대로 옮기는 구형 레이아웃 이전이며
메타데이터 전용 변환이나 디스크 공간 회수가 아니다. 서로 다른 이전 DB의 이력,
원본 보존 여부 및 안전한 변환 절차를 확인하기 전에는 임의로 삭제하지 않는다.
고정 객체 DB 없이 레거시 `FileCatalog`만 존재해도 로컬 소유 재조정은 기존
Catalog의 소유권을 확인해 분류를 격리하고 충돌을 복구 기록으로 보고한다.
새 메타데이터 소유자와 경합하지 않도록 해당 공급자의 쓰기 lease를 획득하며,
Unicode 정규화 또는 대소문자 표기가 같은 인덱스 주소는 실제 파일을 비교한다.
소유권이 모호하거나 잠금을 얻지 못하면 분류를 임의로 이동하지 않는다.
객체 DB를 만들지 않는 세 분류 충돌 회귀와 새 메타데이터 공존 사례가 포함된
SharedStorage 전체 회귀가 macOS에서 통과하였다.

`provider-project-metadata <source-database> <new-database> <container-id>
<source-label> --offline`은 정지된 레거시 DB에서 메타데이터 전용 사본을
만든다. 이 도구는 원본을 지우거나 컨테이너를 전환하지 않으며, 사본을 기존
이력 API에 자동 연결하지 않는다. 완전한 마이그레이션에는 각 출처의 이력 조회,
파일 본문 복구 사본의 보존, 중단 복구와 쓰기 프로세스 중지가 별도로 필요하다.

---
수정: Codex (GPT-6) · 2026-12-17 05:02 KST · 인접 분류 문서와 비공개 분류 문서의 동기화 경계를 구분한다.

## 작성·변경 기록

- 변경: Codex | 2026-12-17T05:02:00+09:00 | 분류 문서의 위치별 복제 범위와 수신 기기의 미검증 사항을 기록한다.

---
수정: Codex (GPT-6) · 2026-12-21 13:40 KST · 메타데이터 전용 이력과 외부 삭제 재조정을 명시한다.
수정: Codex (GPT-6) · 2026-12-21 14:15 KST · 레거시 분류 전용 저장소의 검증 한계를 추가한다.

## 작성·변경 기록

- 변경: Codex | 2026-12-21T13:40:00+09:00 | 삭제 복구 및 레거시 본문 이전의 남은 경계를 기록한다.
- 변경: Codex | 2026-12-21T14:15:36+09:00 | 레거시 분류 전용 저장소의 미해결 회귀를 명시한다.

---
수정: Codex (GPT-6) · 2026-12-21 15:05 KST · 레거시 분류 격리와 메타데이터 투영의 검증 경계를 갱신한다.

## 작성·변경 기록

- 변경: Codex | 2026-12-21T15:05:00+09:00 | 객체 DB 없는 충돌 처리와 미완성 실제 마이그레이션을 구분한다.
- 변경: Codex | 2026-12-21T15:31:01+09:00 | 분류 복구 파일 생성은 공급자 소유 파일 API를 사용한다.
