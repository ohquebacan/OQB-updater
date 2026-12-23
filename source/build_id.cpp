#include "build_id.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "forwarder/nx_types.hpp"

namespace {
    constexpr u32 NCA3 = 0x3341434E, PFS0 = 0x30534650, NSO0 = 0x304F534E;

    // Con un indice por tipo de clave: aplicacion, ocean y sistema.
    constexpr u8 KAEK[3][0x10] = {
        {0x7F, 0x59, 0x97, 0x1E, 0x62, 0x9F, 0x36, 0xA1, 0x30, 0x98, 0x06, 0x6F, 0x21, 0x44, 0xC3, 0x0D},
        {0x32, 0x7D, 0x36, 0x08, 0x5A, 0xD1, 0x75, 0x8D, 0xAB, 0x4E, 0x6F, 0xBA, 0xA5, 0x55, 0xD8, 0x82},
        {0x87, 0x45, 0xF1, 0xBB, 0xA6, 0xBE, 0x79, 0x64, 0x7D, 0x04, 0x8B, 0xA6, 0x7B, 0x5F, 0xDA, 0x4A}};

    bool claveDeCabecera(u8* out)
    {
        constexpr u8 KEK[0x10] = {0x1F, 0x12, 0x91, 0x3A, 0x4A, 0xCB, 0xF0, 0x0D, 0x4C, 0xDE, 0x3A, 0xF6, 0xD5, 0x23, 0x88, 0x2A};
        constexpr u8 KEY[0x20] = {0x5A, 0x3E, 0xD8, 0x4F, 0xDE, 0xC0, 0xD8, 0x26, 0x31, 0xF7, 0xE2, 0x5D, 0x19, 0x7B, 0xF5, 0xD0,
                                  0x1C, 0x9B, 0x7B, 0xFA, 0xF6, 0x28, 0x18, 0x3D, 0x71, 0xF6, 0x4D, 0x73, 0xF1, 0x50, 0xB9, 0xD2};
        u8 kek[0x10];
        return R_SUCCEEDED(splCryptoGenerateAesKek(KEK, 0, 0, kek)) && R_SUCCEEDED(splCryptoGenerateAesKey(kek, KEY, out)) &&
               R_SUCCEEDED(splCryptoGenerateAesKey(kek, KEY + 0x10, out + 0x10));
    }

    int cifraHex(char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; }
}  // namespace

LectorBuildId::LectorBuildId()
{
    this->ncm = R_SUCCEEDED(ncmInitialize());
    this->crypto = R_SUCCEEDED(splCryptoInitialize());
    this->listo = this->ncm && this->crypto && claveDeCabecera(this->claveCabecera);
    if (!this->listo) return;
    constexpr NcmStorageId donde[3] = {NcmStorageId_SdCard, NcmStorageId_BuiltInUser, NcmStorageId_GameCard};
    for (int i = 0; i < 3; ++i) {
        Fuente& f = this->fuentes[i];
        if (R_FAILED(ncmOpenContentStorage(&f.contenido, donde[i]))) continue;
        f.lista = R_SUCCEEDED(ncmOpenContentMetaDatabase(&f.base, donde[i]));
        if (!f.lista) ncmContentStorageClose(&f.contenido);
    }
}

LectorBuildId::~LectorBuildId()
{
    for (Fuente& f : this->fuentes) {
        if (!f.lista) continue;
        ncmContentMetaDatabaseClose(&f.base);
        ncmContentStorageClose(&f.contenido);
    }
    if (this->es) serviceClose(&this->servicioEs);
    if (this->splEs) splEsExit();
    if (this->crypto) splCryptoExit();
    if (this->ncm) ncmExit();
    std::memset(this->claveCabecera, 0, sizeof(this->claveCabecera));
}

// La clave del juego tal como viene en su ticket, todavia cifrada.
bool LectorBuildId::ticket(const FsRightsId& derechos, u8* cifrada)
{
    if (!this->es) this->es = R_SUCCEEDED(smGetService(&this->servicioEs, "es"));
    if (!this->es) return false;
    auto datos = std::make_unique<u8[]>(0x400);
    u64 tam = 0;
    const Result rc = serviceDispatchInOut(&this->servicioEs, 16, derechos, tam, .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                           .buffers = {{datos.get(), 0x400}});
    u32 firma = 0;
    std::memcpy(&firma, datos.get(), sizeof(firma));
    // RSA-2048, el de todos los tickets comunes. Los personales no se pueden leer asi.
    if (R_FAILED(rc) || (firma != 0x10001 && firma != 0x10004)) return false;
    std::memcpy(cifrada, datos.get() + 0x180, 0x10);
    return true;
}

bool LectorBuildId::desdeProdKeys(const u8* cifrada, int generacion, Cifrado& c)
{
    if (!this->clavesLeidas) {
        this->clavesLeidas = true;
        std::ifstream f("/switch/prod.keys");
        std::string linea;
        while (std::getline(f, linea)) {
            const size_t igual = linea.find('=');
            if (linea.rfind("titlekek_", 0) != 0 || igual == std::string::npos) continue;
            std::string valor;
            for (size_t i = igual + 1; i < linea.size(); ++i)
                if (std::isxdigit(static_cast<unsigned char>(linea[i]))) valor += linea[i];
            if (valor.size() != 32) continue;
            std::string bytes;
            for (size_t i = 0; i < valor.size(); i += 2) bytes += static_cast<char>(cifraHex(valor[i]) << 4 | cifraHex(valor[i + 1]));
            this->clavesTitulo[std::strtol(linea.c_str() + 9, nullptr, 16)] = bytes;
        }
    }
    const auto it = this->clavesTitulo.find(std::max(0, generacion - 1));
    if (it == this->clavesTitulo.end()) return false;
    Aes128Context aes;
    aes128ContextCreate(&aes, it->second.data(), false);
    aes128DecryptBlock(&aes, c.clave, cifrada);
    return true;
}

bool LectorBuildId::desdeConsola(const u8* cifrada, int generacion, Cifrado& c)
{
    if (!this->splEs) this->splEs = R_SUCCEEDED(splEsInitialize());
    u8 sellada[0x10];
    if (!this->splEs || R_FAILED(splEsUnwrapAesWrappedTitlekey(cifrada, generacion, sellada))) return false;
    Service* s = splEsGetServiceSession();
    if (R_FAILED(serviceDispatchOut(s, 21, c.ranura))) return false;
    c.enRanura = true;
    const struct {
        u8 clave[0x10];
        u32 ranura;
    } in = {{sellada[0], sellada[1], sellada[2], sellada[3], sellada[4], sellada[5], sellada[6], sellada[7], sellada[8], sellada[9], sellada[10], sellada[11], sellada[12],
             sellada[13], sellada[14], sellada[15]},
            c.ranura};
    if (R_SUCCEEDED(serviceDispatchIn(s, 32, in))) return true;
    this->soltar(c);
    return false;
}

void LectorBuildId::soltar(Cifrado& c)
{
    if (c.enRanura) serviceDispatchIn(splEsGetServiceSession(), 22, c.ranura);
    c = {};
}

// `pos`: desde el inicio del archivo, multiplo de 16, igual que el tamaño.
bool LectorBuildId::descifrar(const Cifrado& c, u64 contadorSeccion, u64 pos, void* datos, size_t tam)
{
    if (c.abierto) return true;
    struct {
        u8 contador[0x10];
        u32 ranura;
    } in{};
    for (int i = 0; i < 8; ++i) {
        in.contador[7 - i] = static_cast<u8>(contadorSeccion >> (8 * i));
        in.contador[15 - i] = static_cast<u8>((pos >> 4) >> (8 * i));
    }
    if (!c.enRanura) {
        Aes128CtrContext ctx;
        aes128CtrContextCreate(&ctx, c.clave, in.contador);
        aes128CtrCrypt(&ctx, datos, datos, tam);
        return true;
    }
    in.ranura = c.ranura;
    std::vector<u8> salida(tam);
    const Result rc = serviceDispatchIn(splEsGetServiceSession(), 15, in,
                                        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out | SfBufferAttr_HipcMapTransferAllowsNonSecure,
                                                         SfBufferAttr_HipcMapAlias | SfBufferAttr_In | SfBufferAttr_HipcMapTransferAllowsNonSecure},
                                        .buffers = {{salida.data(), tam}, {datos, tam}});
    if (R_FAILED(rc)) return false;
    std::memcpy(datos, salida.data(), tam);
    return true;
}

std::string LectorBuildId::leerDe(Fuente& f, const NcmContentMetaKey& meta)
{
    NcmContentId id{};
    if (R_FAILED(ncmContentMetaDatabaseGetContentIdByType(&f.base, &id, &meta, NcmContentType_Program))) {
        this->fallo = "sin programa";
        return "";
    }
    const auto traer = [&](u64 pos, void* out, size_t tam) { return R_SUCCEEDED(ncmContentStorageReadContentIdFile(&f.contenido, out, tam, &id, pos)); };

    auto cab = std::make_unique<fwd::NcaHeader>();
    if (!traer(0, cab.get(), sizeof(*cab))) {
        this->fallo = "no se pudo leer el archivo";
        return "";
    }
    {
        Aes128XtsContext xts;
        aes128XtsContextCreate(&xts, this->claveCabecera, this->claveCabecera + 0x10, false);
        u8* p = reinterpret_cast<u8*>(cab.get());
        for (size_t s = 0; s < sizeof(*cab) / 0x200; ++s) {
            aes128XtsContextResetSector(&xts, s, true);
            aes128XtsDecrypt(&xts, p + s * 0x200, p + s * 0x200, 0x200);
        }
    }
    if (cab->magic != NCA3 || cab->kaek_index > 2) {
        this->fallo = "cabecera que no se entiende";
        return "";
    }
    const int generacion = std::max(cab->old_key_gen, cab->key_gen);

    // El codigo del juego es la seccion PFS0 que tiene un "main".
    for (int s = 0; s < 4; ++s) {
        const auto& zona = cab->fs_table[s];
        const auto& fs = cab->fs_header[s];
        if (zona.media_end_offset <= zona.media_start_offset || fs.fs_type != 1 || fs.hash_type != 2) continue;
        // 1: sin cifrar; 3 y 5: AES-CTR. Con partes quitadas (sparse) las posiciones no son estas.
        u16 quitadas;
        std::memcpy(&quitadas, fs.spares_info + 0x28, sizeof(quitadas));
        if ((fs.encryption_type != 1 && fs.encryption_type != 3 && fs.encryption_type != 5) || quitadas) {
            this->fallo = "seccion con otro formato";
            continue;
        }
        const u64 inicio = (u64)zona.media_start_offset * 0x200 + fs.hash_data.hierarchical_sha256_data.pfs0_layer.offset;
        const u64 fin = (u64)zona.media_end_offset * 0x200;

        Cifrado c;
        // Lee de la seccion ya descifrada, desde cualquier posicion.
        const auto leer = [&](u64 pos, void* out, size_t tam) {
            const u64 desde = pos & ~0xFULL, hasta = (pos + tam + 0xF) & ~0xFULL;
            if (desde < inicio - (inicio & 0xF) || hasta > fin) return false;
            std::vector<u8> b(hasta - desde);
            if (!traer(desde, b.data(), b.size()) || !this->descifrar(c, fs.section_ctr, desde, b.data(), b.size())) return false;
            std::memcpy(out, b.data() + (pos - desde), tam);
            return true;
        };
        struct {
            u32 magia, archivos, nombres, nada;
        } pfs{};
        const auto abre = [&] { return leer(inicio, &pfs, sizeof(pfs)) && pfs.magia == PFS0 && pfs.archivos <= 64 && pfs.nombres <= 0x4000; };

        bool ok = false;
        if (fs.encryption_type == 1) {
            c.abierto = true;
            ok = abre();
        }
        else if (std::any_of(std::begin(cab->rights_id.c), std::end(cab->rights_id.c), [](u8 b) { return b != 0; })) {
            u8 cifrada[0x10];
            if (!this->ticket(cab->rights_id, cifrada)) this->fallo = "sin ticket comun";
            else {
                ok = this->desdeProdKeys(cifrada, generacion, c) && abre();
                if (!ok) {
                    this->soltar(c);
                    ok = this->desdeConsola(cifrada, generacion, c) && abre();
                }
                if (!ok) this->fallo = "la clave del ticket no lo abre";
            }
        }
        else {
            u8 kek[0x10];
            ok = R_SUCCEEDED(splCryptoGenerateAesKek(KAEK[cab->kaek_index], generacion, 0, kek)) &&
                 R_SUCCEEDED(splCryptoGenerateAesKey(kek, cab->key_area[2].area, c.clave)) && abre();
            if (!ok) this->fallo = "la clave de la consola no lo abre";
        }

        std::string bid;
        if (ok) {
            struct Entrada {
                u64 pos, tam;
                u32 nombre, nada;
            };
            std::vector<Entrada> entradas(pfs.archivos);
            std::vector<char> nombres(pfs.nombres + 1, 0);
            const u64 tabla = inicio + sizeof(pfs), textos = tabla + entradas.size() * sizeof(Entrada), datos = textos + pfs.nombres;
            this->fallo = "sin main";
            if (pfs.archivos && leer(tabla, entradas.data(), entradas.size() * sizeof(Entrada)) && leer(textos, nombres.data(), pfs.nombres))
                for (const auto& e : entradas) {
                    if (e.nombre >= pfs.nombres || std::strcmp(nombres.data() + e.nombre, "main") != 0) continue;
                    u8 nso[0x60];
                    u32 magia = 0;
                    if (leer(datos + e.pos, nso, sizeof(nso))) std::memcpy(&magia, nso, sizeof(magia));
                    if (magia != NSO0) break;
                    char txt[17];
                    for (int i = 0; i < 8; ++i) std::snprintf(txt + i * 2, 3, "%02X", nso[0x40 + i]);
                    bid = txt;
                    break;
                }
        }
        this->soltar(c);
        if (!bid.empty() && bid != "0000000000000000") {
            this->fallo.clear();
            return bid;
        }
    }
    return "";
}

std::string LectorBuildId::leer(u64 tid)
{
    this->fallo = this->listo ? "no esta instalado" : "sin acceso a los servicios";
    if (!this->listo) return "";
    // La actualizacion manda; el juego base, si no hay ninguna.
    for (const u64 id : {tid | 0x800, tid}) {
        Fuente* fuente = nullptr;
        NcmContentMetaKey mejor{};
        for (Fuente& f : this->fuentes) {
            NcmContentMetaKey k{};
            if (!f.lista || R_FAILED(ncmContentMetaDatabaseGetLatestContentMetaKey(&f.base, &k, id))) continue;
            if (!fuente || k.version > mejor.version) {
                fuente = &f;
                mejor = k;
            }
        }
        // Con una actualizacion que no se deja leer no se mira el juego base: seria el de otra version.
        if (fuente) return this->leerDe(*fuente, mejor);
    }
    return "";
}
