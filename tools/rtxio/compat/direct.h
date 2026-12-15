// Linux port: <direct.h> _mkdir used by RtxIoResourceExtractor.
#pragma once
#include <sys/stat.h>
#include <sys/types.h>
static inline int _mkdir(const char* path) { return mkdir(path, 0777); }
