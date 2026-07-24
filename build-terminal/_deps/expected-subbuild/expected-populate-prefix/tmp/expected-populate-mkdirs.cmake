# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file LICENSE.rst or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION ${CMAKE_VERSION}) # this file comes with cmake

# If CMAKE_DISABLE_SOURCE_CHANGES is set to true and the source directory is an
# existing directory in our source tree, calling file(MAKE_DIRECTORY) on it
# would cause a fatal error, even though it would be a no-op.
if(NOT EXISTS "C:/OSSProjects/Soundux/build-terminal/_deps/expected-src")
  file(MAKE_DIRECTORY "C:/OSSProjects/Soundux/build-terminal/_deps/expected-src")
endif()
file(MAKE_DIRECTORY
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-build"
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix"
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/tmp"
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/src/expected-populate-stamp"
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/src"
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/src/expected-populate-stamp"
)

set(configSubDirs Debug)
foreach(subDir IN LISTS configSubDirs)
    file(MAKE_DIRECTORY "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/src/expected-populate-stamp/${subDir}")
endforeach()
if(cfgdir)
  file(MAKE_DIRECTORY "C:/OSSProjects/Soundux/build-terminal/_deps/expected-subbuild/expected-populate-prefix/src/expected-populate-stamp${cfgdir}") # cfgdir has leading slash
endif()
