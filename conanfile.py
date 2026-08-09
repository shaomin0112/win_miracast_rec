from conan import ConanFile
from conan.tools.files import copy
from conan.tools.cmake import cmake_layout, CMakeDeps, CMakeToolchain

required_conan_version = ">=2.0"


class WinMiracastRecConan(ConanFile):
    name = "win_miracast_rec"
    settings = "os", "compiler", "build_type", "arch"
    package_type = "application"

    def requirements(self):
        self.requires("fmt/12.1.0")

    def layout(self):
        cmake_layout(self)

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        tc = CMakeToolchain(self)
        tc.generate()
        # 拷贝运行时依赖
        for dep in self.dependencies.values():
            copy(
                self,
                "*.dll",
                dep.cpp_info.bindirs[0] if dep.cpp_info.bindirs else "",
                self.build_folder,
            )
