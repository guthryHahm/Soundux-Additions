# Distributed under the OSI-approved BSD 3-Clause License.  See accompanying
# file Copyright.txt or https://cmake.org/licensing for details.

cmake_minimum_required(VERSION 3.5)

file(MAKE_DIRECTORY
  "C:/OSSProjects/Soundux/build-terminal/_deps/expected-src"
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
