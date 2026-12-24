import os

from conan import ConanFile
from conan.tools.build import check_min_cppstd
from conan.tools.cmake import CMake, cmake_layout
from conan.tools.files import copy


class LLMQoreConan(ConanFile):
    name = "llmqore"
    version = "0.10.0"
    package_type = "library"
    license = "MIT"
    homepage = "https://github.com/Palm1r/llmqore"
    description = "Qt/C++ library for LLM providers, MCP and ACP"

    settings = "os", "arch", "compiler", "build_type"
    options = {"shared": [True, False], "system_qt": [None, "5", "6"]}
    default_options = {"shared": False, "system_qt": None}
    exports_sources = "CMakeLists.txt", "cmake/*", "include/*", "source/*", "LICENSE"
    generators = "CMakeDeps", "CMakeToolchain"

    def layout(self):
        cmake_layout(self)

    def requirements(self):
        if not self.options.system_qt:
            self.requires("qt/[>=6.5 <7]", transitive_headers=True, transitive_libs=True)

    def validate(self):
        check_min_cppstd(self, "20")

    def build(self):
        cmake = CMake(self)
        cmake.configure(
            variables={
                "QT_VERSION_MAJOR": str(self.options.system_qt or 6),
                "LLMQORE_INSTALL": True,
                "LLMQORE_BUILD_TESTS": False,
                "LLMQORE_BUILD_EXAMPLES": False,
                "LLMQORE_BUILD_MCP_BRIDGE": False,
            }
        )
        cmake.build()

    def package(self):
        CMake(self).install()
        copy(self, "LICENSE", self.source_folder, os.path.join(self.package_folder, "licenses"))

    def package_info(self):
        self.cpp_info.libs = ["LLMQore"]
        if not self.options.shared:
            self.cpp_info.defines = ["LLMQORE_STATIC_LIB"]
        self.cpp_info.set_property("cmake_file_name", "LLMQore")
        self.cpp_info.set_property("cmake_target_name", "LLMQore::LLMQore")
        self.cpp_info.set_property("cmake_find_mode", "none")
        self.cpp_info.builddirs = [os.path.join("lib", "cmake", "LLMQore")]
