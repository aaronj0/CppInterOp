#include "Utils.h"

#include "CppInterOp/CppInterOp.h"

#include "gtest/gtest.h"

#include <cstddef>
#include <utility>
#include <vector>

#if defined(__x86_64__) && defined(__linux__)
#include <sys/mman.h>
#endif

using namespace TestUtils;

static int printf_jit(const char* format, ...) {
  llvm::errs() << "printf_jit called!\n";
  return 0;
}

TYPED_TEST(CPPINTEROP_TEST_MODE, Jit_InsertOrReplaceJitSymbol) {
#ifdef __EMSCRIPTEN__
  GTEST_SKIP() << "Test fails for Emscipten builds";
#endif
#ifdef _WIN32
  GTEST_SKIP() << "Disabled on Windows. Needs fixing.";
#endif
  if (TypeParam::isOutOfProcess)
    GTEST_SKIP() << "Test fails for OOP JIT builds";
  std::vector<Decl*> Decls;
  std::string code = R"(
    extern "C" int printf(const char*,...);
    )";

  GetAllTopLevelDecls(code, Decls);

  EXPECT_FALSE(Cpp::InsertOrReplaceJitSymbol("printf", (uint64_t)&printf_jit));

  testing::internal::CaptureStderr();
  Cpp::Process("printf(\"Blah\");");
  std::string cerrs = testing::internal::GetCapturedStderr();
  EXPECT_STREQ(cerrs.c_str(), "printf_jit called!\n");

  EXPECT_TRUE(
      Cpp::InsertOrReplaceJitSymbol("non_existent", (uint64_t)&printf_jit));
  EXPECT_TRUE(Cpp::InsertOrReplaceJitSymbol("non_existent", 0));
}

TYPED_TEST(CPPINTEROP_TEST_MODE, Jit_StreamRedirect) {
  if (TypeParam::isOutOfProcess)
    GTEST_SKIP() << "Test fails for OOP JIT builds";
  TestFixture::CreateInterpreter();
  // printf and etc are fine here.
  // NOLINTBEGIN(cppcoreguidelines-pro-type-vararg)
  Cpp::BeginStdStreamCapture(Cpp::kStdOut);
  Cpp::BeginStdStreamCapture(Cpp::kStdErr);
  printf("StdOut is captured\n");
  fprintf(stderr, "StdErr is captured\n");
  std::cout << "Out captured"
            << "\n";
  std::cerr << "Err captured"
            << "\n";
  std::string CapturedStringErr = Cpp::EndStdStreamCapture();
  std::string CapturedStringOut = Cpp::EndStdStreamCapture();
  EXPECT_STREQ(CapturedStringOut.c_str(), "StdOut is captured\nOut captured\n");
  EXPECT_STREQ(CapturedStringErr.c_str(), "StdErr is captured\nErr captured\n");

  testing::internal::CaptureStdout();
  std::cout << "Out"
            << "\n";
  printf("StdOut\n");
  std::string outs = testing::internal::GetCapturedStdout();
  EXPECT_STREQ(outs.c_str(), "Out\nStdOut\n");

  testing::internal::CaptureStderr();
  std::cerr << "Err"
            << "\n";
  fprintf(stderr, "StdErr\n");
  std::string cerrs = testing::internal::GetCapturedStderr();
  EXPECT_STREQ(cerrs.c_str(), "Err\nStdErr\n");
  // NOLINTEND(cppcoreguidelines-pro-type-vararg)
}

TYPED_TEST(CPPINTEROP_TEST_MODE, Jit_StreamRedirectJIT) {
#ifdef __EMSCRIPTEN__
  GTEST_SKIP() << "Test fails for Emscipten builds";
#endif
#ifdef _WIN32
  GTEST_SKIP() << "Disabled on Windows. Needs fixing.";
#endif
#ifdef CPPINTEROP_USE_CLING
  GTEST_SKIP() << "Test fails for cling builds";
#endif
  TestFixture::CreateInterpreter();
  Interp->process(R"(
    #include <stdio.h>
    printf("%s\n", "Hello World");
    fprintf(stderr, "%s\n", "Hello Err");
    fflush(nullptr);
  )");

  Cpp::BeginStdStreamCapture(Cpp::kStdOut);
  Cpp::BeginStdStreamCapture(Cpp::kStdErr);
  Interp->process(R"(
    #include <stdio.h>
    printf("%s\n", "Hello World");
    fprintf(stderr, "%s\n", "Hello Err");
    fflush(nullptr);
    )");
  std::string CapturedStringErr = Cpp::EndStdStreamCapture();
  std::string CapturedStringOut = Cpp::EndStdStreamCapture();

  EXPECT_STREQ(CapturedStringOut.c_str(), "Hello World\n");
  EXPECT_STREQ(CapturedStringErr.c_str(), "Hello Err\n");
}

// The .eh_frame of every module with exceptions refers to the first module's
// DW.ref.__gxx_personality_v0 through a 32-bit PC-relative fixup. Move new
// mappings more than 2 GiB away before the second module.
TYPED_TEST(CPPINTEROP_TEST_MODE, Jit_ExceptionsAfterDistantMapping) {
#if !defined(__x86_64__) || !defined(__linux__)
  GTEST_SKIP() << "the 32-bit fixup is specific to x86_64 ELF";
#else
#ifdef CPPINTEROP_USE_CLING
  GTEST_SKIP() << "cling sets up its own JIT memory manager";
#endif
  if (TypeParam::isOutOfProcess)
    GTEST_SKIP() << "the mappings are in this process, not in the executor";

  ASSERT_TRUE(TestFixture::CreateInterpreter());
  ASSERT_EQ(0, Cpp::Process(R"(
    int f1() { try { throw 1; } catch (int i) { return i; } }
    int r1 = f1();
  )"));

  std::vector<std::pair<void*, size_t>> Maps;
  auto Reserve = [&Maps](size_t Size) {
    void* P = mmap(nullptr, Size, PROT_NONE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (P != MAP_FAILED)
      Maps.emplace_back(P, Size);
    return P;
  };
  void* Gap = Reserve(size_t(3) << 30);
  if (Gap == MAP_FAILED)
    GTEST_SKIP() << "cannot reserve 3 GiB of address space";
  // Fill the holes above the gap.
  void* Page = nullptr;
  do
    Page = Reserve(4096);
  while (Page != MAP_FAILED && Page > Gap);

  EXPECT_EQ(0, Cpp::Process(R"(
    int f2() { try { throw 2; } catch (int i) { return i; } }
    int r2 = f2();
  )"));
  EXPECT_EQ(2, Cpp::Evaluate("r2").unbox<int>());

  for (auto [P, Size] : Maps)
    munmap(P, Size);
#endif
}
