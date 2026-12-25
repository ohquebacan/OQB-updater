#pragma once
#include <cstdint>
#include <thread>
#include <chrono>
using s64 = std::int64_t; using u64 = std::uint64_t; using u32 = std::uint32_t; using Result = std::uint32_t;
#define R_SUCCEEDED(r) ((r) == 0)
inline void svcSleepThread(s64) { std::this_thread::sleep_for(std::chrono::microseconds(200)); }
