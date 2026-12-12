#pragma once
// Where the tests find the repo's files and the sample mod.
//
// These used to be compile definitions holding absolute paths (COOP_TEST_SOURCE_DIR="<worktree>/tests").
// A compiler cache that makes paths relative to the worktree (sccache with SCCACHE_BASEDIRS,
// tools/dev/dev-build.ps1) hashes such a file the same in every worktree, so a second worktree got
// objects with the first worktree's path compiled in and read (or crashed on) the other worktree's files.
// Now no absolute path is compiled in: CMake writes them to coop_test_paths.txt beside the test program
// (tests/CMakeLists.txt), and these read it once at run time.
#include <string>

namespace coop_test {
const std::string& SourceDir();       // <repo>/tests
const std::string& SampleMod();       // the built hello_mod module
const std::string& SampleModJson();   // <repo>/hookshot/samples/hello-mod/mod.json
}  // namespace coop_test

#define COOP_TEST_SOURCE_DIR (::coop_test::SourceDir())
#define COOP_SAMPLE_MOD (::coop_test::SampleMod())
#define COOP_SAMPLE_MOD_JSON (::coop_test::SampleModJson())
