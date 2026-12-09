"""Compile a client of the standalone mobile-storage CMake target."""
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class MobileStorageModuleImports(unittest.TestCase):
    def test_standalone_target_exports_module_header(self):
        with tempfile.TemporaryDirectory(prefix="mobile-import-", dir=ROOT / "resources") as source_name, \
             tempfile.TemporaryDirectory(prefix="mobile-import-", dir=ROOT / "build") as build_name:
            source = Path(source_name)
            for package, target in (("iiFileProviderNative", "iiFileProvider::Native"),
                                    ("iiJson", "iiJson::iiJson")):
                directory = source / "prefix" / "lib" / "cmake" / package
                directory.mkdir(parents=True)
                (directory / f"{package}Config.cmake").write_text(
                    f"add_library({target} INTERFACE IMPORTED)\n", encoding="utf-8")
                (directory / f"{package}ConfigVersion.cmake").write_text(
                    'set(PACKAGE_VERSION "1.0.0")\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n',
                    encoding="utf-8")
            (source / "consumer.cpp").write_text(
                '#include <iiSocietyContainer>\n#include <type_traits>\n'
                'static_assert(std::is_class_v<iiSocietyContainer::MobileStorage>);\n',
                encoding="utf-8")
            (source / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.24)\nproject(MobileConsumer LANGUAGES CXX)\n'
                f'include("{(ROOT / "cmake/MobileStorageTarget.cmake").as_posix()}")\n'
                'iisociety_add_mobile_storage()\nadd_library(consumer OBJECT consumer.cpp)\n'
                'target_compile_features(consumer PRIVATE cxx_std_23)\n'
                'target_include_directories(consumer PRIVATE '
                '"$<TARGET_PROPERTY:iiSocietyContainerMobileStorage,INTERFACE_INCLUDE_DIRECTORIES>")\n'
                'target_compile_definitions(consumer PRIVATE '
                '"$<TARGET_PROPERTY:iiSocietyContainerMobileStorage,INTERFACE_COMPILE_DEFINITIONS>")\n',
                encoding="utf-8")
            subprocess.run(["cmake", "-S", str(source), "-B", build_name,
                            "-DCMAKE_PREFIX_PATH=" + (source / "prefix").as_posix()], check=True)
            subprocess.run(["cmake", "--build", build_name, "--target", "consumer"], check=True)


if __name__ == "__main__":
    unittest.main()
