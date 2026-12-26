#pragma once
// Lo justo de libnx para compilar source/deep_clean.cpp en la máquina de desarrollo.
#include <cstdint>
#include <cstring>
typedef uint8_t u8; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t s64; typedef u32 Result;
#define R_SUCCEEDED(r) ((r) == 0)
#define R_FAILED(r) ((r) != 0)
#define FS_MAX_PATH 0x301
struct FsFileSystem {}; struct FsDir {};
struct FsDirectoryEntry { char name[FS_MAX_PATH]; int8_t type; s64 file_size; };
enum { FsDirOpenMode_ReadDirs = 1, FsDirOpenMode_ReadFiles = 2, FsDirEntryType_Dir = 0, NcmStorageId_SdCard = 5 };
inline FsFileSystem* fsdevGetDeviceFileSystem(const char*) { return nullptr; }  // tamano() usa std::filesystem
inline Result fsFsOpenDirectory(FsFileSystem*, const char*, u32, FsDir*) { return 1; }
inline Result fsDirRead(FsDir*, s64*, size_t, FsDirectoryEntry*) { return 1; }
inline void fsDirClose(FsDir*) {}
inline Result fsFsDeleteDirectoryRecursively(FsFileSystem*, const char*) { return 1; }
inline Result nsGetTotalSpaceSize(int, s64* t) { *t = 500; return 0; }
inline Result nsGetFreeSpaceSize(int, s64* t) { *t = 20; return 0; }
