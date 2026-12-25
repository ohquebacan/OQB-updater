#pragma once
#include <cstdint>
#include <functional>
#include <string>
namespace download {
long rango(const std::string&, std::uint64_t, std::uint64_t, std::string&, std::uint64_t* = nullptr);
using Recibir = std::function<bool(const std::uint8_t*, std::size_t)>;
long enVivo(const std::string&, const Recibir&);
long enVivoRango(const std::string&, std::uint64_t, std::uint64_t, const Recibir&);
long enVivoDesde(const std::string&, std::uint64_t, std::uint64_t, const Recibir&);
}
