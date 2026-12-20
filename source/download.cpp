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
#include <regex>
#include <string>
#include <thread>

#include "actividad.hpp"
#include "fs.hpp"
#include "progress_event.hpp"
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
                fwrite(data_struct->data, data_struct->offset, 1, data_struct->out);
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

                    if (fp && chunk.offset && can_download)
                        fwrite(chunk.data, 1, chunk.offset, fp);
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

        fclose(chunk.out);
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
            const std::function<bool(const std::uint8_t*, std::size_t)>* recibir;
            bool cortado = false;
        };

        size_t alVivo(void* datos, size_t tam, size_t n, void* userp)
        {
            Vivo* v = static_cast<Vivo*>(userp);
            if (ProgressEvent::instance().getInterupt()) return 0;
            if (!(*v->recibir)(static_cast<const std::uint8_t*>(datos), tam * n)) {
                v->cortado = true;
                return 0;
            }
            return tam * n;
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
        Vivo v{&recibir};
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
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &codigo);
        curl_easy_cleanup(curl);
        if (rc != CURLE_OK || v.cortado) codigo = 0;
        ProgressEvent::instance().setStep(ProgressEvent::instance().getMax());
        return codigo;
    }

}  // namespace download
