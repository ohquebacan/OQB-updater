#pragma once

#include <switch.h>

#include <map>
#include <string>

/* El Build ID del juego tal como esta instalado: los 8 primeros bytes del que
   lleva su ejecutable, que es con lo que Atmosphère busca el archivo de trucos.
   Se abre el programa de la actualizacion (o del juego base si no hay) y se lee
   solo la cabecera. La clave del juego sale de la propia consola; si el juego
   tiene ticket, de prod.keys y, si no esta en la SD, de la consola. Todo lo leido se comprueba con su firma (NCA3,
   PFS0, NSO0): si algo no cuadra, no hay Build ID, nunca uno equivocado. */
class LectorBuildId
{
public:
    LectorBuildId();
    ~LectorBuildId();
    LectorBuildId(const LectorBuildId&) = delete;
    LectorBuildId& operator=(const LectorBuildId&) = delete;

    // 16 cifras en mayusculas, o "" (y en error() el paso que fallo).
    std::string leer(u64 tid);
    const std::string& error() const { return this->fallo; }

private:
    struct Fuente {
        NcmContentStorage contenido{};
        NcmContentMetaDatabase base{};
        bool lista = false;
    };
    Fuente fuentes[3];  // SD, memoria interna y cartucho
    // Con que se descifra una seccion: una clave, o una ranura de la consola que ya la tiene.
    struct Cifrado {
        bool abierto = false, enRanura = false;  // abierto: la seccion no va cifrada
        u8 clave[0x10]{};
        u32 ranura = 0;
    };
    bool ncm = false, crypto = false, es = false, splEs = false, listo = false;
    Service servicioEs{};
    u8 claveCabecera[0x20]{};
    std::map<int, std::string> clavesTitulo;  // titlekek_xx de prod.keys, por generacion
    bool clavesLeidas = false;
    std::string fallo;

    std::string leerDe(Fuente& f, const NcmContentMetaKey& meta);
    bool ticket(const FsRightsId& derechos, u8* cifrada);
    bool desdeProdKeys(const u8* cifrada, int generacion, Cifrado& c);
    bool desdeConsola(const u8* cifrada, int generacion, Cifrado& c);
    bool descifrar(const Cifrado& c, u64 contadorSeccion, u64 pos, void* datos, size_t tam);
    void soltar(Cifrado& c);
};
