#include <atomic>
#include <cstring>
#include <unistd.h>
#include <sys/socket.h>
#include <mutex>
#include "download.hpp"

#include <curl/curl.h>
#include <math.h>
#include <mbedtls/base64.h>
#include <switch.h>
#include <time.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <regex>
#include <string>
#include <thread>

#include "actividad.hpp"
#include "fs.hpp"
#include "constants.hpp"
#include "progress_event.hpp"
#include "relevo.hpp"
#include "utils.hpp"

namespace i18n = brls::i18n;
using namespace i18n::literals;

constexpr const char API_AGENT[] = "HamletDuFromage";
constexpr int _1MiB = 0x100000;

using json = nlohmann::ordered_json;

namespace download {

    /* Si la ultima conexion con GitHub no se pudo hacer (no conecta, no
       resuelve, se corta al conectar). Pasa en algunas redes que bloquean o
       limitan a GitHub mientras el resto de internet anda: el error lo dice. */
    namespace {
        std::atomic<bool> g_githubSinRed{false};

        void anotar(CURL* curl, CURLcode rc)
        {
            char* url = nullptr;
            curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &url);
            if (!url || !std::strstr(url, "github")) return;
            if (rc == CURLE_OK)
                g_githubSinRed = false;
            else if (rc == CURLE_COULDNT_CONNECT || rc == CURLE_COULDNT_RESOLVE_HOST || rc == CURLE_SSL_CONNECT_ERROR ||
                     (rc == CURLE_OPERATION_TIMEDOUT && [curl] {
                         curl_off_t bajado = 0;
                         curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &bajado);
                         return bajado == 0;
                     }()))
                g_githubSinRed = true;
        }
    }  // namespace

    bool githubSinRespuesta() { return g_githubSinRed; }

    /* Las conexiones se abren y se cierran de a una (5.0.0). Con la cola bajando
       y otra conexion a la vez (el icono de un acceso directo), la app se caia
       en _socketGetFd: la tabla de descriptores de newlib no aguanta dos hilos
       abriendo y cerrando sockets juntos. */
    namespace {
        std::mutex& candadoSockets()
        {
            static std::mutex m;
            return m;
        }
        curl_socket_t abrirSocket(void*, curlsocktype, struct curl_sockaddr* a)
        {
            std::lock_guard<std::mutex> l(candadoSockets());
            return socket(a->family, a->socktype, a->protocol);
        }
        int cerrarSocket(void*, curl_socket_t s)
        {
            std::lock_guard<std::mutex> l(candadoSockets());
            return close(s);
        }
    }  // namespace

    void protegerSockets(CURL* curl)
    {
        if (!curl) return;
        curl_easy_setopt(curl, CURLOPT_OPENSOCKETFUNCTION, abrirSocket);
        curl_easy_setopt(curl, CURLOPT_CLOSESOCKETFUNCTION, cerrarSocket);
    }

    namespace {

        std::chrono::_V2::steady_clock::time_point time_old;
        double dlold;

        typedef struct
        {
            char* memory;
            size_t size;
        } MemoryStruct_t;

        typedef struct
        {
            u_int8_t* data;
            size_t data_size;
            u_int64_t offset;
            FILE* out;
            Aes128CtrContext* aes;
        } ntwrk_struct_t;

        static size_t WriteMemoryCallback(void* contents, size_t size, size_t num_files, void* userp)
        {
            if (ProgressEvent::instance().getInterupt()) {
                return 0;
            }
            ntwrk_struct_t* data_struct = (ntwrk_struct_t*)userp;
            size_t realsize = size * num_files;

            if (realsize + data_struct->offset >= data_struct->data_size) {
                // Si la SD no guarda todo, se corta: no es una descarga buena.
                if (fwrite(data_struct->data, 1, data_struct->offset, data_struct->out) != data_struct->offset) return 0;
                data_struct->offset = 0;
            }

            if (data_struct->aes)
                aes128CtrCrypt(data_struct->aes, &data_struct->data[data_struct->offset], contents, realsize);
            else
                memcpy(&data_struct->data[data_struct->offset], contents, realsize);

            data_struct->offset += realsize;
            data_struct->data[data_struct->offset] = 0;
            return realsize;
        }

        int download_progress(void* p, double dltotal, double dlnow, double ultotal, double ulnow)
        {
            if (dltotal <= 0.0) return 0;

            double fractionDownloaded = dlnow / dltotal;
            int counter = (int)(fractionDownloaded * ProgressEvent::instance().getMax());  // 20 is the number of increments
            ProgressEvent::instance().setStep(std::min(ProgressEvent::instance().getMax() - 1, counter));
            ProgressEvent::instance().setNow(dlnow);
            ProgressEvent::instance().setTotalCount(dltotal);
            auto time_now = std::chrono::steady_clock::now();
            double elasped_time = ((std::chrono::duration<double>)(time_now - time_old)).count();
            if (elasped_time > 1.2f) {
                ProgressEvent::instance().setSpeed((dlnow - dlold) / elasped_time);
                dlold = dlnow;
                time_old = time_now;
            }
            return 0;
        }

        struct MemoryStruct
        {
            char* memory;
            size_t size;
        };

        static size_t WriteMemoryCallback2(void* contents, size_t size, size_t nmemb, void* userp)
        {
            size_t realsize = size * nmemb;
            struct MemoryStruct* mem = (struct MemoryStruct*)userp;

            char* ptr = static_cast<char*>(realloc(mem->memory, mem->size + realsize + 1));
            if (ptr == NULL) {
                /* out of memory! */
                return 0;
            }

            mem->memory = ptr;
            memcpy(&(mem->memory[mem->size]), contents, realsize);
            mem->size += realsize;
            mem->memory[mem->size] = 0;

            return realsize;
        }

        /* Sin esto, curl usa sus valores por defecto: 300 segundos para
           conectar y ningun limite total. Una consola con WiFi conectado pero
           sin salida real — un portal cautivo, una regla de DNS que se pase de
           la raya — deja la app esperando minutos sin decir nada. */
        constexpr long CONNECT_TIMEOUT_S = 10;

        // Las consultas de catalogo y version son unos pocos KB: si no estan en
        // medio minuto, no van a estar.
        constexpr long API_TIMEOUT_S = 30;

        // Una descarga grande no puede llevar limite total — un firmware
        // completo tarda lo que tarde — asi que se corta por otro lado: si no
        // llegan ni 100 bytes por segundo durante un minuto, esta parada.
        constexpr long STALLED_SPEED_BYTES = 100;
        constexpr long STALLED_SECONDS = 60;

        /* Opciones de red comunes. `totalTimeout` en 0 significa sin limite
           total, para las transferencias largas.

           Las cuatro opciones se escriben siempre, incluso para desactivarlas.
           No es por gusto: checkSize() y la descarga comparten el mismo handle,
           y las opciones de curl se quedan puestas de una llamada a la otra. Si
           esta funcion solo escribiera la rama que le toca, el limite de 30
           segundos de la comprobacion seguiria vivo durante la descarga y
           cortaria un firmware entero a la mitad. */
        void setTimeouts(CURL* curl, long totalTimeout)
        {
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, CONNECT_TIMEOUT_S);

            // 0 desactiva el limite total.
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, totalTimeout > 0 ? totalTimeout : 0L);

            // El corte por transferencia parada solo aplica donde no hay limite
            // total; 0 lo desactiva.
            const bool stallGuard = totalTimeout <= 0;
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, stallGuard ? STALLED_SPEED_BYTES : 0L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, stallGuard ? STALLED_SECONDS : 0L);
        }

        bool checkSize(CURL* curl, const std::string& url)
        {
            curl_off_t dl;
            curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
            curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
            setTimeouts(curl, API_TIMEOUT_S);
            anotar(curl, curl_easy_perform(curl));
            auto res = curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &dl);
            if (!res) {
                s64 freeStorage;
                if (R_SUCCEEDED(fs::getFreeStorageSD(freeStorage)) && dl * 2.5 > freeStorage) {
                    return false;
                }
            }
            return true;
        }

        std::string mega_id(std::string url)
        {
            auto len = url.length();

            if (len < 52)
                throw std::invalid_argument("Invalid URL.");

            bool old_link = url.find("#!") < len;

            /* Start from the last '/' and add 2 characters if old link format starting with '#!' */
            auto init_pos = url.find_last_of('/') + (old_link ? 2 : 0) + 1;

            /* End with the last '#' or "!" if its the old link format */
            auto end_pos = url.find_last_of(old_link ? '!' : '#');

            /* Finally crop the url */
            std::string id = url.substr(init_pos, end_pos - init_pos);

            if (id.length() != 8)
                throw std::invalid_argument("Invalid URL ID.");

            return id;
        }

        std::string mega_url(std::string url)
        {
            std::string id = mega_id(url);

            json request = json::array({{
                {"a", "g"},
                {"g", 1},
                {"p", id},
            }});

            std::string body = request.dump();
            std::string output;

            auto curl = curl_easy_init();

            download::protegerSockets(curl);
            curl_easy_setopt(curl, CURLOPT_URL, "https://g.api.mega.co.nz/cs");
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &output);
            curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
            setTimeouts(curl, API_TIMEOUT_S);
            curl_easy_setopt(
                curl,
                CURLOPT_WRITEFUNCTION,
                +[](void* buffer, size_t size, size_t nmemb, void* userp) -> size_t {
                    std::string* output = reinterpret_cast<std::string*>(userp);
                    size_t actual_size = size * nmemb;
                    output->append(reinterpret_cast<char*>(buffer), actual_size);
                    return actual_size;
                });

            anotar(curl, curl_easy_perform(curl));

            json response = json::parse(output);

            curl_easy_cleanup(curl);

            s64 freeStorage;
            s64 fileSize = response[0]["s"];
            if (R_SUCCEEDED(fs::getFreeStorageSD(freeStorage)) && fileSize * 2.5 > freeStorage)
                return "";

            return response[0]["g"];
        }

        std::string mega_node_key(std::string url)
        {
            /* Check if old link format */
            auto len = url.length();

            if (len < 52)
                throw std::invalid_argument("Invalid URL.");

            bool old_link = url.find("#!") < len;

            /* End with the last '#' or "!" if its the old link format */
            auto end_pos = url.find_last_of(old_link ? '!' : '#') + 1;

            /* Crop the URL to get the file key */
            std::string key = url.substr(end_pos, len - end_pos);

            /* Replace URL characters with B64 characters */
            std::replace(key.begin(), key.end(), '_', '/');
            std::replace(key.begin(), key.end(), '-', '+');

            /* Add padding */
            auto key_len = key.length();
            unsigned pad = 4 - key_len % 4;
            key.append(pad, '=');

            /* The encoded key should have 44 characters to produce a 32 byte node key */
            if (key.length() != 44)
                throw std::invalid_argument("Invalid URL key.");

            std::string decoded(key.size() * 3 / 4, 0);
            size_t olen = 0;

            mbedtls_base64_decode(
                reinterpret_cast<unsigned char*>(decoded.data()),
                decoded.size(),
                &olen,
                reinterpret_cast<const unsigned char*>(key.c_str()),
                key.size());

            /**
             * The encoded base64 is (usually?) 43 characters long. With padding it goes
             * to 44. When we calculate the decoded size, we need to allocate 33 bytes.
             * But the last encoded character is padding, and combined with the last
             * valid character, it should produce a 32 byte node key.
             */
            decoded.resize(olen);
            if (decoded.size() != 32)
                throw std::invalid_argument("Invalid node key.");

            return decoded;
        }

        std::string mega_key(const std::string& node_key)
        {
            std::string key(16, 0);

            reinterpret_cast<uint64_t*>(key.data())[0] =
                reinterpret_cast<const uint64_t*>(node_key.data())[0] ^
                reinterpret_cast<const uint64_t*>(node_key.data())[2];
            reinterpret_cast<uint64_t*>(key.data())[1] =
                reinterpret_cast<const uint64_t*>(node_key.data())[1] ^
                reinterpret_cast<const uint64_t*>(node_key.data())[3];

            return key;
        }

        std::string mega_iv(const std::string& node_key)
        {
            std::string iv(16, 0);
            reinterpret_cast<uint64_t*>(iv.data())[0] =
                reinterpret_cast<const uint64_t*>(node_key.data())[2];

            return iv;
        }
    }  // namespace

    long downloadFile(const std::string& url, const std::string& output, int api)
    {
        std::vector<std::uint8_t> dummy;
        return downloadFile(url, dummy, output, api);
    }

    long downloadFile(const std::string& url, std::vector<std::uint8_t>& res, const std::string& output, int api)
    {
        const char* out = output.c_str();
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        ntwrk_struct_t chunk = {0};
        long status_code = 0;
        time_old = std::chrono::steady_clock::now();
        dlold = 0.0f;
        bool can_download = true;
        bool is_mega = (url.find("mega.nz") != std::string::npos);
        std::string real_url = is_mega ? mega_url(url) : url;

        if (is_mega) {
            std::string node_key = mega_node_key(url);
            std::string key = mega_key(node_key);
            std::string iv = mega_iv(node_key);

            chunk.aes = static_cast<Aes128CtrContext*>(malloc(sizeof(Aes128CtrContext)));
            aes128CtrContextCreate(chunk.aes, key.c_str(), iv.c_str());
        }

        if (curl) {
            FILE* fp = fopen(out, "wb");
            if (fp || *out == 0) {
                chunk.data = static_cast<u_int8_t*>(malloc(_1MiB));
                chunk.data_size = _1MiB;
                chunk.out = fp;

                if (*out != 0) {
                    can_download = is_mega ? !real_url.empty() : checkSize(curl, url);
                }

                if (can_download) {
                    if (*out != 0)
                        actividad::paso(actividad::texto("descargando", actividad::nombre(is_mega ? output : url)));
                    curl_easy_setopt(curl, CURLOPT_URL, real_url.c_str());
                    curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
                    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
                    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
                    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
                    curl_easy_setopt(curl, CURLOPT_NOBODY, 0L);
                    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteMemoryCallback);
                    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &chunk);
                    setTimeouts(curl, 0);

                    if (api == OFF) {
                        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
                        curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, download_progress);
                    }
                    const CURLcode rc = curl_easy_perform(curl);
                    anotar(curl, rc);
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status_code);
                    /* Si la transferencia no termino, el servidor pudo haber
                       respondido 200 igual: la conexion se corto despues. Lo que
                       quedo es un archivo a medias, y eso no es un exito. */
                    if (rc != CURLE_OK) status_code = 0;

                    if (fp && chunk.offset && can_download && fwrite(chunk.data, 1, chunk.offset, fp) != chunk.offset)
                        status_code = 0;
                    if (*out != 0 && rc == CURLE_OK && status_code < 400) {
                        curl_off_t bajados = 0;
                        curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &bajados);
                        actividad::paso(actividad::texto("descargado", actividad::nombre(output), fmt::format("{:.1f}", bajados / 1048576.0)));
                    }

                    curl_easy_cleanup(curl);
                    ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
                }
            }
        }

        if (chunk.out && fclose(chunk.out) != 0) status_code = 0;
        if (!can_download) {
            // Antes: crash + quit desde el hilo de trabajo. Ahora es un error mas.
            status_code = STATUS_NO_SPACE;
            res = {};
        }

        if (*out == 0) {
            res.assign(chunk.data, chunk.data + chunk.offset);
        }

        free(chunk.data);
        free(chunk.aes);

        return status_code;
    }

    namespace {
        // Un .nro recien bajado: el codigo y, detras, el icono, la ficha y el
        // romfs, segun los tamanos que dicen sus dos cabeceras.
        bool nroEntero(const std::string& ruta)
        {
            FILE* f = std::fopen(ruta.c_str(), "rb");
            if (!f) return false;
            std::fseek(f, 0, SEEK_END);
            const std::uint64_t total = static_cast<std::uint64_t>(std::max(0L, std::ftell(f)));
            std::uint8_t cab[0x20] = {}, extra[0x38] = {};
            std::uint32_t codigo = 0;
            std::fseek(f, 0, SEEK_SET);
            bool bien = std::fread(cab, 1, sizeof(cab), f) == sizeof(cab) && std::memcmp(cab + 0x10, "NRO0", 4) == 0;
            std::memcpy(&codigo, cab + 0x18, sizeof(codigo));
            bien = bien && total >= codigo;
            if (bien && total > codigo) {
                std::fseek(f, static_cast<long>(codigo), SEEK_SET);
                if (std::fread(extra, 1, sizeof(extra), f) == sizeof(extra) && std::memcmp(extra, "ASET", 4) == 0) {
                    for (int i = 0; i < 3; ++i) {
                        std::uint64_t desde = 0, largo = 0;
                        std::memcpy(&desde, extra + 8 + i * 16, 8);
                        std::memcpy(&largo, extra + 16 + i * 16, 8);
                        const std::uint64_t resto = total - codigo;
                        if (largo && (desde > resto || largo > resto - desde)) bien = false;
                    }
                }
            }
            std::fclose(f);
            return bien;
        }
    }  // namespace

    long bajarYReemplazar(const std::string& url, const std::string& destino)
    {
        const std::string parte = destino + ".parte", viejo = destino + ".viejo";
        std::error_code ec;
        // Un reemplazo anterior que se corto entre los dos cambios de nombre.
        if (std::filesystem::exists(viejo, ec)) {
            if (std::filesystem::exists(destino, ec)) std::filesystem::remove(viejo, ec);
            else std::filesystem::rename(viejo, destino, ec);
        }

        long estado = downloadFile(url, parte, OFF);
        const bool esNro = destino.size() > 4 && destino.compare(destino.size() - 4, 4, ".nro") == 0;
        if (estado == 200 && esNro && !nroEntero(parte)) estado = 0;
        if (estado == 200) {
            const bool habia = std::filesystem::exists(destino, ec);
            ec.clear();
            if (habia) std::filesystem::rename(destino, viejo, ec);
            if (!ec) {
                std::filesystem::rename(parte, destino, ec);
                std::error_code otro;
                if (!ec) std::filesystem::remove(viejo, otro);
                else if (habia) std::filesystem::rename(viejo, destino, otro);
            }
            if (ec) estado = 0;
        }
        if (estado != 200) {
            std::filesystem::remove(parte, ec);
            ProgressEvent::instance().setStatusCode(estado == 0 ? STATUS_DOWNLOAD_FAILED : estado);
        }
        return estado;
    }

    std::string fetchTitle(const std::string& url)
    {
        CURL* curl_handle;
        struct MemoryStruct chunk;

        chunk.memory = static_cast<char*>(malloc(1)); /* will be grown as needed by the realloc above */
        chunk.size = 0;                               /* no data at this point */

        curl_handle = curl_easy_init();

        download::protegerSockets(curl_handle);
        curl_easy_setopt(curl_handle, CURLOPT_URL, url);
        curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback2);
        curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, (void*)&chunk);
        curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, API_AGENT);

        curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
        setTimeouts(curl_handle, API_TIMEOUT_S);
        anotar(curl_handle, curl_easy_perform(curl_handle));

        /* check for errors */
        std::string ver = "-1";
        std::string s = std::string(chunk.memory);
        std::regex rgx("<title>.+</title>");
        std::smatch match;
        if (std::regex_search(s, match, rgx)) {
            // ver = std::stoi(match[0]);
            // std::cout << match[0].str().substr(match[0].str().find(" ") + 1, 6) << std::endl;
            ver = match[0].str().substr(match[0].str().find(" ") + 1, 5);
        }
        curl_easy_cleanup(curl_handle);
        free(chunk.memory);

        return ver;
    }

    long downloadPage(const std::string& url, std::string& res, const std::vector<std::string>& headers, const std::string& body)
    {
        CURL* curl_handle;
        struct MemoryStruct chunk;
        struct curl_slist* list = NULL;
        long status_code;

        chunk.memory = static_cast<char*>(malloc(1)); /* will be grown as needed by the realloc above */
        chunk.size = 0;                               /* no data at this point */

        curl_handle = curl_easy_init();

        download::protegerSockets(curl_handle);
        curl_easy_setopt(curl_handle, CURLOPT_URL, url.c_str());
        if (!headers.empty()) {
            for (auto& h : headers) {
                list = curl_slist_append(list, h.c_str());
            }
            curl_easy_setopt(curl_handle, CURLOPT_HTTPHEADER, list);
        }
        if (body != "") {
            curl_easy_setopt(curl_handle, CURLOPT_POSTFIELDS, body.c_str());
        }

        curl_easy_setopt(curl_handle, CURLOPT_WRITEFUNCTION, WriteMemoryCallback2);
        curl_easy_setopt(curl_handle, CURLOPT_WRITEDATA, (void*)&chunk);
        curl_easy_setopt(curl_handle, CURLOPT_USERAGENT, API_AGENT);

        curl_easy_setopt(curl_handle, CURLOPT_SSL_VERIFYPEER, 0L);
        setTimeouts(curl_handle, API_TIMEOUT_S);
        anotar(curl_handle, curl_easy_perform(curl_handle));
        curl_easy_getinfo(curl_handle, CURLINFO_RESPONSE_CODE, &status_code);
        curl_easy_cleanup(curl_handle);
        res = std::string(chunk.memory);
        free(chunk.memory);

        return status_code;
    }

    long getRequest(const std::string& url, nlohmann::ordered_json& res, const std::vector<std::string>& headers, const std::string& body)
    {
        std::string request;
        long status_code = downloadPage(url, request, headers, body);

        if (json::accept(request))
            res = nlohmann::ordered_json::parse(request);
        else
            res = nlohmann::ordered_json::object();

        return status_code;
    }

    std::vector<std::pair<std::string, std::string>> getLinks(const std::string& url)
    {
        nlohmann::ordered_json request;
        getRequest(url, request);

        std::vector<std::pair<std::string, std::string>> res;
        for (auto it = request.begin(); it != request.end(); ++it) {
            res.push_back(std::make_pair(it.key(), it.value()));
        }
        return res;
    }

    std::vector<std::pair<std::string, std::string>> getLinksFromJson(const nlohmann::ordered_json& json_object)
    {
        std::vector<std::pair<std::string, std::string>> res;
        for (auto it = json_object.begin(); it != json_object.end(); ++it) {
            res.push_back(std::make_pair(it.key(), it.value()));
        }
        return res;
    }

    namespace {
        struct Texto {
            std::string* s;
            size_t maximo;
        };

        size_t aTexto(void* datos, size_t tam, size_t n, void* destino)
        {
            auto* t = static_cast<Texto*>(destino);
            const size_t total = tam * n;
            if (t->s->size() + total > t->maximo)
                return 0;
            t->s->append(static_cast<const char*>(datos), total);
            return total;
        }
    }  // namespace

    long textoCorto(const std::string& url, std::string& out, long segundos, size_t maximo)
    {
        out.clear();
        Texto destino{&out, maximo};
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        if (!curl)
            return 0;
        long codigo = 0;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "OQB-updater");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, segundos);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, segundos);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, aTexto);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &destino);
        const CURLcode rc = curl_easy_perform(curl);
        anotar(curl, rc);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        return rc == CURLE_OK ? codigo : 0;
    }

    long textoCancelable(const std::string& url, std::string& out, long segundos, size_t maximo, const std::atomic<bool>& cancelar)
    {
        out.clear();
        Texto destino{&out, maximo};
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        if (!curl)
            return 0;
        long codigo = 0;
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "OQB-updater");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, segundos);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, segundos);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, aTexto);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &destino);
        curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");  // lo que esta libcurl sepa descomprimir
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, const_cast<std::atomic<bool>*>(&cancelar));
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, +[](void* c, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int { return static_cast<std::atomic<bool>*>(c)->load() ? 1 : 0; });
        const CURLcode rc = curl_easy_perform(curl);
        anotar(curl, rc);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        return rc == CURLE_OK ? codigo : 0;
    }

    namespace {
        size_t alTexto(void* datos, size_t tam, size_t n, void* destino)
        {
            static_cast<std::string*>(destino)->append(static_cast<char*>(datos), tam * n);
            return tam * n;
        }

        size_t cabecera(char* datos, size_t tam, size_t n, void* destino)
        {
            const std::string linea(datos, tam * n);
            std::string bajo = linea;
            for (auto& c : bajo) c = std::tolower(static_cast<unsigned char>(c));
            if (bajo.rfind("content-range:", 0) == 0) {
                const auto barra = linea.rfind('/');
                if (barra != std::string::npos) *static_cast<std::uint64_t*>(destino) = std::strtoull(linea.c_str() + barra + 1, nullptr, 10);
            }
            return tam * n;
        }

        struct Vivo {
            Relevo* relevo;
            bool cortado = false;
            std::uint64_t bytes = 0;
        };

        size_t alVivo(void* datos, size_t tam, size_t n, void* userp)
        {
            Vivo* v = static_cast<Vivo*>(userp);
            if (ProgressEvent::instance().getInterupt()) return 0;
            v->bytes += tam * n;
            if (!v->relevo->entregar(static_cast<const std::uint8_t*>(datos), tam * n)) {
                v->cortado = true;
                return 0;
            }
            return tam * n;
        }

        /* Los hilos salen todos en el nucleo de la pantalla. Este pasa el hilo
           actual a otro y, al salir, lo deja como estaba. */
        class EnNucleo
        {
        public:
            explicit EnNucleo(int nucleo)
            {
                this->hay = R_SUCCEEDED(svcGetThreadCoreMask(&this->antes, &this->mascara, CUR_THREAD_HANDLE)) &&
                            R_SUCCEEDED(svcSetThreadCoreMask(CUR_THREAD_HANDLE, nucleo, 1u << nucleo));
            }
            ~EnNucleo()
            {
                if (this->hay) svcSetThreadCoreMask(CUR_THREAD_HANDLE, this->antes, this->mascara);
            }

        private:
            s32 antes = 0;
            u64 mascara = 0;
            bool hay = false;
        };

        // Cuanto tardo cada parte de una descarga: dice si frena la red o la SD.
        void anotarVelocidad(const std::string& nombre, const Vivo& v, const Relevo& r, double total)
        {
            if (v.bytes < 8u * 1024u * 1024u || total <= 0) return;
            static std::mutex m;
            static bool primera = true;  // un registro por cada vez que se abre la app
            std::lock_guard<std::mutex> l(m);
            if (FILE* f = std::fopen((std::string(CONFIG_PATH) + "velocidad.log").c_str(), primera ? "w" : "a")) {
                primera = false;
                const double mb = v.bytes / 1048576.0;
                std::fprintf(f, "%s: %.1f MB en %.1f s, %.2f MB/s, %s\n", nombre.c_str(), mb, total, mb / total, r.enDosHilos() ? "dos hilos" : "un hilo");
                std::fprintf(f, "  red esperando a la SD %.1f s | SD esperando a la red %.1f s | descomprimir y escribir %.1f s\n", r.esperaSd, r.esperaRed, r.trabajo);
                std::fclose(f);
            }
        }
    }  // namespace

    long rango(const std::string& url, std::uint64_t desde, std::uint64_t hasta, std::string& out, std::uint64_t* total)
    {
        out.clear();
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        if (!curl) return 0;
        std::uint64_t tam = 0;
        const std::string r = std::to_string(desde) + "-" + std::to_string(hasta);
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_RANGE, r.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, alTexto);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &out);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, cabecera);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &tam);
        setTimeouts(curl, API_TIMEOUT_S * 2);
        long codigo = 0;
        const CURLcode rcRango = curl_easy_perform(curl);
        anotar(curl, rcRango);
        if (rcRango == CURLE_OK) curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        if (total) *total = tam;
        return codigo;
    }

    long enVivo(const std::string& url, const std::function<bool(const std::uint8_t*, std::size_t)>& recibir)
    {
        return enVivoRango(url, 0, 0, recibir);
    }

    long enVivoRango(const std::string& url, std::uint64_t desde, std::uint64_t hasta, const std::function<bool(const std::uint8_t*, std::size_t)>& recibir)
    {
        // desde == hasta == 0: el archivo entero (enVivo).
        const bool conRango = desde != 0 || hasta != 0;
        const std::string r = std::to_string(desde) + "-" + std::to_string(hasta);
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        if (!curl) return 0;
        time_old = std::chrono::steady_clock::now();
        dlold = 0.0f;
        // La red en el nucleo 2 y la escritura en el 1; la pantalla sigue en el 0.
        EnNucleo nucleo(2);
        Relevo relevo(recibir, [] { return ProgressEvent::instance().getInterupt(); }, [] { svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1); });
        Vivo v{&relevo};
        const auto empezo = std::chrono::steady_clock::now();
        actividad::paso(actividad::texto("descargando", actividad::nombre(url)));
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        if (conRango) curl_easy_setopt(curl, CURLOPT_RANGE, r.c_str());
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, alVivo);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &v);
        // Bloques grandes: menos llamadas y escrituras mas largas en la SD.
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512L * 1024L);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_PROGRESSFUNCTION, download_progress);
        setTimeouts(curl, 0);
        long codigo = 0;
        const CURLcode rc = curl_easy_perform(curl);
        anotar(curl, rc);
        // Lo que quede en la reserva se escribe antes de seguir.
        if (!relevo.terminar()) v.cortado = true;
        anotarVelocidad(actividad::nombre(url), v, relevo, std::chrono::duration<double>(std::chrono::steady_clock::now() - empezo).count());
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        if (rc != CURLE_OK || v.cortado) codigo = 0;
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        return codigo;
    }

    namespace {
        struct Retoma {
            Vivo vivo;
            CURL* curl;
            std::uint64_t desde, total, totalServidor = 0;
            bool revisado = false, sirve = false;
        };

        size_t alRetomar(void* datos, size_t tam, size_t n, void* userp)
        {
            Retoma* r = static_cast<Retoma*>(userp);
            if (!r->revisado) {
                long codigo = 0;
                curl_easy_getinfo(r->curl, CURLINFO_RESPONSE_CODE, &codigo);
                r->revisado = true;
                r->sirve = codigo == 206 && r->totalServidor == r->total;
            }
            return r->sirve ? alVivo(datos, tam, n, &r->vivo) : 0;
        }

        int avanceRetoma(void* userp, curl_off_t, curl_off_t bajado, curl_off_t, curl_off_t)
        {
            const Retoma* r = static_cast<const Retoma*>(userp);
            if (ProgressEvent::instance().getInterupt()) return 1;  // aunque la red este parada
            return download_progress(nullptr, r->total, r->desde + bajado, 0, 0);
        }
    }  // namespace

    long enVivoDesde(const std::string& url, std::uint64_t desde, std::uint64_t total, const std::function<bool(const std::uint8_t*, std::size_t)>& recibir)
    {
        CURL* curl = curl_easy_init();
        download::protegerSockets(curl);
        if (!curl) return 0;
        time_old = std::chrono::steady_clock::now();
        dlold = desde;
        EnNucleo nucleo(2);
        Relevo relevo(recibir, [] { return ProgressEvent::instance().getInterupt(); }, [] { svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1); });
        Retoma r{{&relevo}, curl, desde, total};
        const std::string trozo = std::to_string(desde) + "-" + std::to_string(total - 1);
        const auto empezo = std::chrono::steady_clock::now();
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_USERAGENT, API_AGENT);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        curl_easy_setopt(curl, CURLOPT_RANGE, trozo.c_str());
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, cabecera);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &r.totalServidor);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, alRetomar);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &r);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512L * 1024L);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &r);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, avanceRetoma);
        setTimeouts(curl, 0);
        long codigo = 0;
        const CURLcode rc = curl_easy_perform(curl);
        anotar(curl, rc);
        if (!relevo.terminar()) r.vivo.cortado = true;
        anotarVelocidad(actividad::nombre(url), r.vivo, relevo, std::chrono::duration<double>(std::chrono::steady_clock::now() - empezo).count());
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        if (codigo >= 400) return codigo;
        if (r.revisado && !r.sirve) return STATUS_INCOMPLETE_DOWNLOAD;
        return rc == CURLE_OK && !r.vivo.cortado ? codigo : 0;
    }

}  // namespace download
