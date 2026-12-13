#pragma once

#include <cstdint>
#include <string>
#include <vector>

/* Firmware de la radio Bluetooth para los Joy-Con en hekate.

   El sistema le carga un parche (patchram) al chip Bluetooth al arrancar; sin
   él, el chip suelta la conexión con los Joy-Con a los pocos segundos. Ese
   parche va dentro del módulo bluetooth de la consola (010000000000000B), en
   su rodata, como una lista de comandos HCI Write_RAM (4C FC) que termina en
   Launch_RAM (4E FC). No se reparte con el pack: se saca de la propia consola
   y se deja en /bootloader/bluetooth/BCM4356A3.hcd, que es lo que lee Nyx. */
namespace btFirmware {

    // Descompresión de un bloque LZ4 (formato de los NSO). false si los datos
    // no cuadran con el tamaño esperado.
    bool lz4Bloque(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen);

    // Busca la lista de comandos en un rodata ya descomprimido. Vacío si no
    // está o no termina en Launch_RAM.
    std::vector<uint8_t> buscarPatchram(const uint8_t* datos, size_t largo);

    // Extrae el rodata de un NSO completo y busca ahí la lista.
    std::vector<uint8_t> desdeNso(const std::vector<uint8_t>& nso);

    // Igual que en Nyx: registros HCI vendor (xx FC len ...) hasta el final.
    bool valido(const std::vector<uint8_t>& hcd);

    // Al abrir la app: si el archivo no está o no es válido, lo prepara.
    // Nunca muestra nada ni se cae; lo que pasó queda en arranque.log.
    void alAbrir();

}  // namespace btFirmware
