#pragma once

#include <functional>

#include "cliente.hpp"

namespace clienteOqb {
    /* Sin certificado, el codigo de la consola para que OQB la registre y el
       boton de activar; con el, el codigo de soporte. `alActivar`: para que quien
       abrio la pagina actualice lo que muestra. */
    void abrir(std::function<void(const cliente::Estado&)> alActivar = {});
}  // namespace clienteOqb
