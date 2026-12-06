#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <new>
#include <string>
#include <vector>

#include "llama.h"
#include "index_html.h"

extern "C" {
    ggml_backend_reg_t ggml_backend_cpu_reg(void);
    void ggml_backend_register(ggml_backend_reg_t reg);
    int sceSystemServiceGetAppIdOfBigApp(void);
    struct OrbisAppInfo { int appId; char titleId[16]; char unk[64]; }; int sceKernelGetAppInfo(int appId, OrbisAppInfo *info);
}

__attribute__((used)) size_t sceLibcHeapSize = 1024ULL * 1024ULL * 1024ULL;
__attribute__((used)) unsigned int sceLibcHeapExtendedAlloc = 1;

static volatile bool g_use_mmap_new = false;
static uint8_t *g_new_pool = nullptr;
static volatile size_t g_new_off = 0;
static constexpr size_t NEW_POOL_SIZE = 128ULL * 1024ULL * 1024ULL;

static void *ps4_scoped_alloc(size_t size, size_t align) {
    if (size == 0) size = 16;
    if (align < 16) align = 16;
    if (!g_use_mmap_new) {
        void *p = nullptr;
        return (posix_memalign(&p, align, size) == 0) ? p : nullptr;
    }
    if (size >= 262144) {
        size_t total = (size + align + 0x3FFF) & ~0x3FFFULL;
        void *base = mmap((void *)0x500000000ULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (base == MAP_FAILED || !base) return nullptr;
        return (void *)(((uintptr_t)base + align - 1) & ~(align - 1));
    }
    if (!g_new_pool) {
        void *p = mmap((void *)0x500000000ULL, NEW_POOL_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
        if (p == MAP_FAILED || !p) return nullptr;
        g_new_pool = (uint8_t *)p;
    }
    size_t needed = size + align;
    size_t off = __atomic_fetch_add(&g_new_off, needed, __ATOMIC_SEQ_CST);
    if (off + needed > NEW_POOL_SIZE) {
        void *p = nullptr;
        return (posix_memalign(&p, align, size) == 0) ? p : nullptr;
    }
    return (void *)(((uintptr_t)(g_new_pool + off) + align - 1) & ~(align - 1));
}

void *operator new(std::size_t size) { void *p = ps4_scoped_alloc(size, 16); if (!p) throw std::bad_alloc(); return p; }
void *operator new[](std::size_t size) { void *p = ps4_scoped_alloc(size, 16); if (!p) throw std::bad_alloc(); return p; }
void *operator new(std::size_t size, std::align_val_t al) { void *p = ps4_scoped_alloc(size, (size_t)al); if (!p) throw std::bad_alloc(); return p; }
void *operator new[](std::size_t size, std::align_val_t al) { void *p = ps4_scoped_alloc(size, (size_t)al); if (!p) throw std::bad_alloc(); return p; }
void operator delete(void *) noexcept {}
void operator delete[](void *) noexcept {}
void operator delete(void *, std::size_t) noexcept {}
void operator delete[](void *, std::size_t) noexcept {}
void operator delete(void *, std::align_val_t) noexcept {}
void operator delete[](void *, std::align_val_t) noexcept {}

static bool g_boot_locked = false;
static std::string g_locked_model_name = "";

static long get_kernel_boottime() {
    struct timeval bt{};
    size_t len = sizeof(bt);
    if (sysctlbyname("kern.boottime", &bt, &len, nullptr, 0) == 0) {
        return (long)bt.tv_sec;
    }
    return 0;
}

static void check_boot_lock() {
    FILE *fp = fopen("/data/llama/.boot_lock", "r");
    if (!fp) return;
    long saved_bt = 0;
    char mname[256] = {0};
    int n = fscanf(fp, "%ld %255s", &saved_bt, mname);
    fclose(fp);
    long cur_bt = get_kernel_boottime();
    if (n >= 1 && saved_bt != 0 && cur_bt != 0 && cur_bt == saved_bt) {
        g_boot_locked = true;
        g_locked_model_name = mname;
    } else {
        unlink("/data/llama/.boot_lock");
    }
}

static void write_boot_lock(const std::string &model) {
    g_boot_locked = true;
    g_locked_model_name = model;
    FILE *fp = fopen("/data/llama/.boot_lock", "w");
    if (fp) {
        fprintf(fp, "%ld %s\n", get_kernel_boottime(), model.c_str());
        fclose(fp);
    }
}

static FILE *g_log_fp = nullptr;
static llama_model *g_model = nullptr;
static llama_context *g_ctx = nullptr;
static llama_sampler *g_sampler = nullptr;
static std::string g_loaded_model_name = "";
static int g_past_tokens = 0;
static bool g_system_prompt_sent = false;
static constexpr int MAX_CTX_TOKENS = 512;
static constexpr int MAX_GEN_TOKENS = 96;

static void log_line(const char *fmt, ...) {
    if (!g_log_fp) return;
    va_list args; va_start(args, fmt);
    vfprintf(g_log_fp, fmt, args); va_end(args);
    fflush(g_log_fp);
}

static void crash_handler(int sig, siginfo_t *info, void *ucontext) {
    (void)ucontext;
    if (g_log_fp) {
        fprintf(g_log_fp, "\n[CRASH] Signal=%d addr=%p\n", sig, info ? info->si_addr : nullptr);
        fflush(g_log_fp); fclose(g_log_fp);
    }
    _exit(128 + sig);
}

static void install_crash_handlers() {
    struct sigaction sa; memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler; sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, nullptr); sigaction(SIGBUS, &sa, nullptr);
    sigaction(SIGILL, &sa, nullptr); sigaction(SIGABRT, &sa, nullptr);
}

static void llama_log_cb(ggml_log_level level, const char *text, void *user_data) {
    (void)level; (void)user_data;
    if (g_log_fp && text) { fputs(text, g_log_fp); fflush(g_log_fp); }
}

static std::vector<std::string> list_gguf_models() {
    std::vector<std::string> models;
    DIR *dir = opendir("/data/llama");
    if (!dir) return models;
    struct dirent *ent;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name.size() > 5 && name.substr(name.size() - 5) == ".gguf") models.push_back(name);
    }
    closedir(dir);
    std::sort(models.begin(), models.end());
    return models;
}

static void reset_conversation() {
    g_past_tokens = 0; g_system_prompt_sent = false;
    if (g_ctx) llama_memory_clear(llama_get_memory(g_ctx), true);
    if (g_sampler) llama_sampler_reset(g_sampler);
}

static void unload_current_model() {
    reset_conversation();
    if (g_sampler) { llama_sampler_free(g_sampler); g_sampler = nullptr; }
    if (g_ctx) { llama_free(g_ctx); g_ctx = nullptr; }
    if (g_model) { llama_model_free(g_model); g_model = nullptr; }
    if (g_new_pool) { munmap(g_new_pool, NEW_POOL_SIZE); g_new_pool = nullptr; g_new_off = 0; }
    g_loaded_model_name.clear();
}

static bool load_model_by_name(const std::string &filename) {
    if (g_model || g_boot_locked) return false;
    std::string full_path = "/data/llama/" + filename;
    log_line("[PS4-LLAMA] Loading model: %s\n", full_path.c_str());

    llama_model_params mparams = llama_model_default_params();
    mparams.n_gpu_layers = 0;
    mparams.load_mode = LLAMA_LOAD_MODE_NONE;
    mparams.lazy_mode = LLAMA_LAZY_MODE_OFF;
    mparams.use_extra_bufts = true;

    g_use_mmap_new = true;
    g_model = llama_model_load_from_file(full_path.c_str(), mparams);
    if (!g_model) {
        g_use_mmap_new = false;
        log_line("[PS4-LLAMA] Failed loading %s\n", full_path.c_str());
        return false;
    }

    llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx = MAX_CTX_TOKENS;
    cparams.n_batch = 128;
    cparams.n_ubatch = 128;
    cparams.n_threads = 1;
    cparams.n_threads_batch = 1;

    g_use_mmap_new = false;
    g_ctx = llama_init_from_model(g_model, cparams);
    if (!g_ctx) {
        llama_model_free(g_model);
        g_model = nullptr;
        log_line("[PS4-LLAMA] Failed creating context\n");
        return false;
    }

    auto sparams = llama_sampler_chain_default_params();
    g_sampler = llama_sampler_chain_init(sparams);
    llama_sampler_chain_add(g_sampler, llama_sampler_init_temp(0.6f));
    llama_sampler_chain_add(g_sampler, llama_sampler_init_top_p(0.9f, 1));
    llama_sampler_chain_add(g_sampler, llama_sampler_init_dist(42));

    g_loaded_model_name = filename;
    write_boot_lock(filename);
    reset_conversation();
    log_line("[PS4-LLAMA] Model ready: %s\n", filename.c_str());
    return true;
}

static std::string url_decode(const std::string &src) {
    std::string out; out.reserve(src.size());
    for (size_t i = 0; i < src.size(); i++) {
        if (src[i] == '+') out.push_back(' ');
        else if (src[i] == '%' && i + 2 < src.size()) {
            char hex[3] = {src[i + 1], src[i + 2], 0};
            out.push_back((char)strtol(hex, nullptr, 16)); i += 2;
        } else out.push_back(src[i]);
    }
    return out;
}

static std::string json_escape(const std::string &s) {
    std::string out; out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); out += b; }
        else out.push_back((char)c);
    }
    return out;
}

static bool send_all(int fd, const void *buf, size_t len) {
    const char *p = (const char *)buf; size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static void send_json(int fd, const std::string &body) {
    std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
    send_all(fd, resp.data(), resp.size());
}

static void send_sse_event(int fd, const std::string &json_payload) {
    std::string msg = "data: " + json_payload + "\n\n";
    send_all(fd, msg.data(), msg.size());
}

static void stream_chat_response(int client_fd, const std::string &prompt) {
    const char *hdr = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n";
    send_all(client_fd, hdr, strlen(hdr));
    if (!g_model || !g_ctx || !g_sampler) { send_sse_event(client_fd, "{\"error\":\"No model loaded.\"}"); return; }

    g_use_mmap_new = true;
    const llama_vocab *vocab = llama_model_get_vocab(g_model);

    std::string turn_text = "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n";

    std::vector<llama_token> tokens(turn_text.size() + 32);
    int n_tokens = llama_tokenize(vocab, turn_text.c_str(), (int)turn_text.size(), tokens.data(), (int)tokens.size(), (g_past_tokens == 0), true);
    if (n_tokens < 0) { g_use_mmap_new = false; send_sse_event(client_fd, "{\"error\":\"Tokenize failed.\"}"); return; }
    tokens.resize(n_tokens);

    if (g_past_tokens + n_tokens + MAX_GEN_TOKENS >= MAX_CTX_TOKENS) {
        reset_conversation();
        std::string fresh = "<|im_start|>user\n" + prompt + "<|im_end|>\n<|im_start|>assistant\n";
        tokens.resize(fresh.size() + 32);
        n_tokens = llama_tokenize(vocab, fresh.c_str(), (int)fresh.size(), tokens.data(), (int)tokens.size(), true, true);
        tokens.resize(n_tokens); g_system_prompt_sent = true;
    }

    llama_batch batch = llama_batch_init(512, 0, 1);
    for (int i = 0; i < n_tokens; i++) {
        batch.token[i] = tokens[i]; batch.pos[i] = g_past_tokens + i;
        batch.n_seq_id[i] = 1; batch.seq_id[i][0] = 0; batch.logits[i] = (i == n_tokens - 1);
    }
    batch.n_tokens = n_tokens;

    if (llama_decode(g_ctx, batch) != 0) { llama_batch_free(batch); g_use_mmap_new = false; send_sse_event(client_fd, "{\"error\":\"Decode failed.\"}"); return; }
    g_past_tokens += n_tokens;

    auto t0 = std::chrono::steady_clock::now();
    int generated = 0;
    for (int i = 0; i < MAX_GEN_TOKENS; i++) {
        llama_token id = llama_sampler_sample(g_sampler, g_ctx, -1);
        llama_sampler_accept(g_sampler, id);
        if (llama_vocab_is_eog(vocab, id)) {
            std::string end_turn = "<|im_end|>\n";
            std::vector<llama_token> et(8);
            int ne = llama_tokenize(vocab, end_turn.c_str(), (int)end_turn.size(), et.data(), 8, false, true);
            if (ne > 0 && g_past_tokens + ne < MAX_CTX_TOKENS) {
                for (int k = 0; k < ne; k++) { batch.token[k] = et[k]; batch.pos[k] = g_past_tokens + k; batch.n_seq_id[k] = 1; batch.seq_id[k][0] = 0; batch.logits[k] = false; }
                batch.n_tokens = ne;
                if (llama_decode(g_ctx, batch) == 0) g_past_tokens += ne;
            }
            break;
        }
        char buf[128];
        int n = llama_token_to_piece(vocab, id, buf, sizeof(buf), 0, true);
        if (n > 0) send_sse_event(client_fd, "{\"token\":\"" + json_escape(std::string(buf, n)) + "\"}");
        generated++;
        if (g_past_tokens + 1 >= MAX_CTX_TOKENS) break;
        batch.n_tokens = 1; batch.token[0] = id; batch.pos[0] = g_past_tokens++;
        batch.n_seq_id[0] = 1; batch.seq_id[0][0] = 0; batch.logits[0] = true;
        if (llama_decode(g_ctx, batch) != 0) break;
    }

    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double tps = (secs > 0.001) ? (generated / secs) : 0.0;
    char done_buf[128];
    snprintf(done_buf, sizeof(done_buf), "{\"done\":true,\"tokens\":%d,\"tps\":%.2f,\"ctx\":%d}", generated, tps, g_past_tokens);
    send_sse_event(client_fd, done_buf);
    llama_batch_free(batch);
    g_use_mmap_new = false;
}

static std::string get_query_param(const std::string &path, const std::string &key) {
    size_t qpos = path.find('?');
    if (qpos == std::string::npos) return "";
    std::string query = path.substr(qpos + 1);
    std::string prefix = key + "=";
    size_t pos = 0;
    while (pos < query.size()) {
        size_t amp = query.find('&', pos);
        std::string pair = (amp == std::string::npos) ? query.substr(pos) : query.substr(pos, amp - pos);
        if (pair.rfind(prefix, 0) == 0) return url_decode(pair.substr(prefix.size()));
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return "";
}

int main() {
    mkdir("/data/llama", 0777);
    check_boot_lock();
    g_log_fp = fopen("/data/llama/debug.log", "w");
    install_crash_handlers();
    log_line("[PS4-LLAMA] PS4-Llama started.\n");

    ggml_backend_register(ggml_backend_cpu_reg());
    llama_backend_init();
    llama_log_set(llama_log_cb, nullptr);

    int srv_fd = socket(AF_INET, SOCK_STREAM, 0);
    int opt = 1;
    setsockopt(srv_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(8940);

    if (bind(srv_fd, (sockaddr *)&addr, sizeof(addr)) < 0) return 1;
    listen(srv_fd, 8);
    log_line("[PS4-LLAMA] Listening on port 8940\n");

    bool running = true;
    while (running) {
        sockaddr_in cli_addr{};
        socklen_t cli_len = sizeof(cli_addr);
        int cli_fd = accept(srv_fd, (sockaddr *)&cli_addr, &cli_len);
        if (cli_fd < 0) continue;

        char req_buf[4096] = {0};
        ssize_t r = recv(cli_fd, req_buf, sizeof(req_buf) - 1, 0);
        if (r <= 0) { close(cli_fd); continue; }

        std::string req(req_buf, r);
        size_t sp1 = req.find(' ');
        size_t sp2 = (sp1 != std::string::npos) ? req.find(' ', sp1 + 1) : std::string::npos;
        std::string path = (sp1 != std::string::npos && sp2 != std::string::npos) ? req.substr(sp1 + 1, sp2 - sp1 - 1) : "/";

        if (path.rfind("/chat", 0) == 0) {
            stream_chat_response(cli_fd, get_query_param(path, "q"));
        } else if (path.rfind("/status", 0) == 0) {
            auto models = list_gguf_models();
            std::string arr = "[";
            for (size_t i = 0; i < models.size(); i++) {
                if (i) arr += ",";
                arr += "\"" + json_escape(models[i]) + "\"";
            }
            arr += "]";
            send_json(cli_fd, "{\"loaded\":\"" + json_escape(g_loaded_model_name) + "\",\"locked\":" + std::string(g_boot_locked ? "true" : "false") + ",\"locked_name\":\"" + json_escape(g_locked_model_name) +  "\",\"models\":" + arr + "}");
        } else if (path.rfind("/load", 0) == 0) {
            std::string m = get_query_param(path, "model");
            if (g_model || g_boot_locked) {
                send_json(cli_fd, "{\"ok\":false,\"locked\":true}");
            } else {
                bool ok = !m.empty() && load_model_by_name(m);
                send_json(cli_fd, std::string("{\"ok\":") + (ok ? "true}" : "false}"));
            }
        } else if (path.rfind("/clear", 0) == 0) {
            reset_conversation();
            send_json(cli_fd, "{\"ok\":true}");
        } else if (path.rfind("/exit", 0) == 0) {
            send_json(cli_fd, "{\"ok\":true}");
            running = false;
        } else {
            std::string hdr = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: " +
                              std::to_string(index_html_len) + "\r\nConnection: close\r\n\r\n";
            send_all(cli_fd, hdr.data(), hdr.size());
            send_all(cli_fd, index_html, index_html_len);
        }
        close(cli_fd);
    }

    unload_current_model();
    llama_backend_free();
    close(srv_fd);
    if (g_log_fp) fclose(g_log_fp);
    return 0;
}
