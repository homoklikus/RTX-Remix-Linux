/* Test zaladowania biblioteki runtime przez dlopen(RTLD_NOW). */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char** argv) {
  if (argc < 2) {
    printf("uzycie: dlopen_test <biblioteka.so> [--create-device]\n");
    return 2;
  }
  void* handle = dlopen(argv[1], RTLD_NOW);
  if (handle == NULL) {
    printf("dlopen failed: %s\n", dlerror());
    return 1;
  }
  printf("dlopen RTLD_NOW: OK\n");
  fflush(stdout);
  return 0;
}
