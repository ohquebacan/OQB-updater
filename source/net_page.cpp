#include "net_page.hpp"

#include <switch.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <json.hpp>
#include <vector>

#include "constants.hpp"
#include "fs.hpp"
#include "utils.hpp"
#include "vista_oqb.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;
using json = nlohmann::ordered_json;

namespace {
    std::string ipTexto(const u8* ip) { return fmt::format("{}.{}.{}.{}", ip[0], ip[1], ip[2], ip[3]); }

    bool leerIp(const std::string& t, u8* salida)
    {
        unsigned a[4];
        char sobra;
        if (std::sscanf(t.c_str(), "%u.%u.%u.%u%c", &a[0], &a[1], &a[2], &a[3], &sobra) != 4) return false;
        for (unsigned v : a)
            if (v > 255) return false;
        for (int i = 0; i < 4; ++i) salida[i] = u8(a[i]);
        return true;
    }

    bool marcado(const json& v, const char* clave)
    {
        if (!v.contains(clave)) return false;
        return v[clave].is_boolean() ? v[clave].get<bool>() : v[clave].is_number() && v[clave].get<int>() != 0;
    }
    std::string texto(const json& v, const char* clave) { return v.contains(clave) && v[clave].is_string() ? v[clave].get<std::string>() : ""; }

    class Pagina : public vista::VistaLista
    {
    public:
        Pagina()
        {
            this->tocarAbre = false;
            this->leer();
            // Los ajustes propios del usuario, primero.
            const json suyos = fs::parseJsonFile(INTERNET_JSON);
            if (suyos.is_array())
                for (const auto& v : suyos)
                    if (v.is_object()) this->perfiles.push_back({texto(v, "name").empty() ? "internet.json" : texto(v, "name"), "menus/net/p_tuyo"_i18n, v});
            const auto poner = [this](const char* clave, json v) {
                const std::string k = std::string("menus/net/") + clave;
                this->perfiles.push_back({i18n::getStr(k), i18n::getStr(k + "_sub"), std::move(v)});
            };
            poner("p_usa", {{"dns1", "207.246.121.77"}, {"dns2", "163.172.141.219"}});
            poner("p_eu", {{"dns1", "163.172.141.219"}, {"dns2", "207.246.121.77"}});
            poner("p_dns", {{"dns_auto", true}});
            poner("p_google", {{"dns1", "8.8.8.8"}, {"dns2", "8.8.4.4"}});
            poner("p_ip", {{"ip_auto", true}});
            poner("p_lan", {{"ip_addr", fmt::format("10.13.{}.{}", randomGet64() % 256, randomGet64() % 253 + 2)}, {"subnet_mask", "255.255.0.0"}, {"gateway", "10.13.37.1"}});
            poner("p_mtu", {{"mtu", 1500}});
            if (this->hay) this->accion("menus/net/aplicar"_i18n, brls::Key::A, [this] { this->aceptar(); });
        }

        ~Pagina() override
        {
            if (this->esperando) brls::Application::unblockInputs();
        }

    protected:
        int total() const override { return (int)this->perfiles.size(); }

        void fila(const vista::Pincel& p, int i, float y, bool) override
        {
            float w = 0.0f;
            if (this->enUso(this->perfiles[i].valores)) w = p.der(622.0f, y + 30.0f, "menus/net/en_uso"_i18n, 17.0f, p.verde, 120.0f) + 16.0f;
            p.izq(146.0f, y + 30.0f, this->perfiles[i].nombre, 20.0f, p.texto, 476.0f - w);
        }

        void aceptar() override
        {
            if (this->hay && !this->esperando) this->aplicar(this->perfiles[this->elegida]);
        }

        void pintar(const vista::Pincel& p) override
        {
            if (!this->hay) {
                p.izq(130.0f, 130.0f, "menus/net/sin_conexion"_i18n, 24.0f, p.texto);
                p.izq(130.0f, 166.0f, "menus/net/sin_conexion_sub"_i18n, 18.0f, p.tenue);
                return;
            }
            // Salir justo despues de aplicar cerraba la app: se espera un momento.
            if (this->esperando && std::chrono::steady_clock::now() > this->hasta) {
                this->esperando = false;
                brls::Application::unblockInputs();
                this->leer();
                brls::Application::notify(fmt::format("menus/net/aplicado"_i18n, this->perfiles[this->elegida].nombre));
            }
            const auto& d = this->red.ip_setting_data;
            const std::string automatica = "menus/net/automatica"_i18n;
            const std::pair<std::string, std::string> cajas[4] = {
                {"menus/net/tu_ip"_i18n, this->ip},
                {"menus/net/dns1"_i18n, d.dns_setting.is_automatic ? automatica : ipTexto(d.dns_setting.primary_dns_server.addr)},
                {"menus/net/dns2"_i18n, d.dns_setting.is_automatic ? automatica : ipTexto(d.dns_setting.secondary_dns_server.addr)},
                {"menus/net/mtu"_i18n, std::to_string(d.mtu)}};
            for (int i = 0; i < 4; ++i) {
                const float x = 130.0f + i * 260.0f;
                p.caja(x, 106.0f, 240.0f, 76.0f);
                p.izq(x + 18.0f, 130.0f, cajas[i].first, 15.0f, p.tenue, 204.0f);
                p.izq(x + 18.0f, 157.0f, cajas[i].second, 20.0f, p.texto, 204.0f);
            }
            this->lista(p, {134.0f, 202.0f, 492.0f, 60.0f, 7});

            const Perfil& e = this->perfiles[this->elegida];
            p.caja(670.0f, 206.0f, 480.0f, 376.0f);
            p.izq(696.0f, 242.0f, e.nombre, 24.0f, p.texto, 428.0f);
            float y = std::max(366.0f, p.parrafo(696.0f, 273.0f, e.desc, 19.0f, p.claro, 430.0f, 29.0f) + 12.0f);
            p.raya(696.0f, y, 428.0f);
            y += 32.0f;
            const auto renglon = [&](const std::string& a, const std::string& b, NVGcolor c) {
                const float w = p.der(1124.0f, y, b, 18.0f, c, 220.0f);
                p.izq(696.0f, y, a, 18.0f, p.tenue, 412.0f - w);
                y += 36.0f;
            };
            const json& v = e.valores;
            if (marcado(v, "ip_auto")) renglon("menus/net/ip"_i18n, automatica, p.texto);
            else if (v.contains("ip_addr")) renglon("menus/net/ip"_i18n, texto(v, "ip_addr"), p.texto);
            if (v.contains("subnet_mask")) renglon("menus/net/mascara"_i18n, texto(v, "subnet_mask"), p.texto);
            if (v.contains("gateway")) renglon("menus/net/puerta"_i18n, texto(v, "gateway"), p.texto);
            if (marcado(v, "dns_auto")) renglon("DNS", automatica, p.texto);
            else {
                if (v.contains("dns1")) renglon("menus/net/dns1"_i18n, texto(v, "dns1"), p.texto);
                if (v.contains("dns2")) renglon("menus/net/dns2"_i18n, texto(v, "dns2"), p.texto);
            }
            if (v.contains("mtu") && v["mtu"].is_number()) renglon("menus/net/mtu"_i18n, std::to_string(v["mtu"].get<int>()), p.texto);
            // Un ajuste propio puede traerlo todo: entonces ya no entra (ni hace falta) lo de abajo.
            if (y < 520.0f) renglon("menus/net/resto"_i18n, "menus/net/no_cambia"_i18n, p.verde);
            if (y < 540.0f || this->esperando)
                p.izq(696.0f, 556.0f, this->esperando ? "menus/net/aplicando"_i18n : "menus/net/vuelve"_i18n, 16.0f, this->esperando ? p.acento : p.tenue, 428.0f);
        }

    private:
        struct Perfil {
            std::string nombre, desc;
            json valores;
        };

        void leer()
        {
            this->hay = false;
            if (R_FAILED(nifmInitialize(NifmServiceType_User))) return;
            static const Uuid nada{};
            this->hay = R_SUCCEEDED(nifmGetCurrentNetworkProfile(&this->red)) && std::memcmp(&this->red.uuid, &nada, sizeof(nada)) != 0 && this->red.ip_setting_data.mtu;
            u32 ip = 0;
            this->ip = R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip ? ipTexto(reinterpret_cast<const u8*>(&ip)) : "—";
            nifmExit();
        }

        bool enUso(const json& v) const
        {
            const auto& d = this->red.ip_setting_data;
            const auto igual = [&v](const char* clave, const u8* tiene) {
                u8 pide[4];
                return !v.contains(clave) || (leerIp(texto(v, clave), pide) && std::memcmp(pide, tiene, 4) == 0);
            };
            if (!this->hay) return false;
            if (marcado(v, "ip_auto") && !d.ip_address_setting.is_automatic) return false;
            if (marcado(v, "dns_auto") && !d.dns_setting.is_automatic) return false;
            if (v.contains("mtu") && (!v["mtu"].is_number() || v["mtu"].get<int>() != d.mtu)) return false;
            if ((v.contains("dns1") || v.contains("dns2")) &&
                (d.dns_setting.is_automatic || !igual("dns1", d.dns_setting.primary_dns_server.addr) || !igual("dns2", d.dns_setting.secondary_dns_server.addr)))
                return false;
            if (v.contains("ip_addr")) {
                // La de lan-play se sortea: vale cualquiera de su red.
                if (d.ip_address_setting.is_automatic || !igual("gateway", d.ip_address_setting.gateway.addr)) return false;
            }
            return true;
        }

        void aplicar(const Perfil& e)
        {
            const json& v = e.valores;
            Result rc = nifmInitialize(NifmServiceType_Admin);
            if (R_SUCCEEDED(rc)) {
                NifmNetworkProfileData r;
                rc = nifmGetCurrentNetworkProfile(&r);
                if (R_SUCCEEDED(rc)) {
                    auto& ip = r.ip_setting_data.ip_address_setting;
                    auto& dns = r.ip_setting_data.dns_setting;
                    if (leerIp(texto(v, "ip_addr"), ip.current_addr.addr)) ip.is_automatic = 0;
                    leerIp(texto(v, "subnet_mask"), ip.subnet_mask.addr);
                    leerIp(texto(v, "gateway"), ip.gateway.addr);
                    if (leerIp(texto(v, "dns1"), dns.primary_dns_server.addr)) dns.is_automatic = 0;
                    if (leerIp(texto(v, "dns2"), dns.secondary_dns_server.addr)) dns.is_automatic = 0;
                    if (v.contains("mtu") && v["mtu"].is_number()) r.ip_setting_data.mtu = u16(v["mtu"].get<int>());
                    if (v.contains("ip_auto")) ip.is_automatic = marcado(v, "ip_auto");
                    if (v.contains("dns_auto")) dns.is_automatic = marcado(v, "dns_auto");
                    rc = nifmSetNetworkProfile(&r, &r.uuid);
                    nifmSetWirelessCommunicationEnabled(true);
                }
                nifmExit();
            }
            if (R_FAILED(rc)) {
                util::showDialogBoxInfo(fmt::format("menus/net/fallo"_i18n, fmt::format("{:04}-{:04}", 2000 + R_MODULE(rc), R_DESCRIPTION(rc))));
                return;
            }
            this->esperando = true;
            this->hasta = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
            brls::Application::blockInputs();
        }

        std::vector<Perfil> perfiles;
        NifmNetworkProfileData red{};
        std::string ip;
        bool hay = false, esperando = false;
        std::chrono::steady_clock::time_point hasta;
    };
}  // namespace

namespace internet {
    void abrir() { vista::abrir("menus/net/title"_i18n, new Pagina()); }
}  // namespace internet
