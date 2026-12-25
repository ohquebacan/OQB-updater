#pragma once
#include <switch.h>
#include <cstdio>
#include <string>
namespace fs { void createTree(std::string); FILE* abrirParaEscribir(const std::string&, std::uint64_t); Result getFreeStorageSD(s64&); }
