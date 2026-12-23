#pragma once

#include <json.hpp>

namespace firmwares {
    // La lista de firmwares del catalogo: se bajan a la SD y se instalan con Daybreak.
    void abrir(const nlohmann::ordered_json& nxlinks);
}  // namespace firmwares
