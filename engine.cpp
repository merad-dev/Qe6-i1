#include "engine.h"

#include <algorithm>
#include <cstring>

#include "ggml-backend.h"
#include "llama.h"

namespace {

bool g_backend = false;

void logSink(ggml_log_level level, const char* text, void*) {
    if (text && level >= GGML_LOG_LEVEL_WARN) logLine(text);
}

// يرجع طول أطول جزء من البداية ينتهي عند حد حرف UTF-8 كامل
size_t completeLength(const std::string& s) {
    size_t n = s.size();
    size_t back = 0;
    while (back < 4 && back < n) {
        unsigned char c = static_cast<unsigned char>(s[n - 1 - back]);
        if ((c & 0xC0) == 0x80) { back++; continue; }
        size_t need = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
        return (back + 1 >= need) ? n : n - 1 - back;
    }
    return n;
}

bool render(const std::string& tmpl, const std::vector<ChatMsg>& msgs, size_t from, std::string& prompt) {
    std::vector<llama_chat_message> chat;
    size_t total = 0;
    for (size_t i = 0; i < msgs.size(); i++) {
        if (i != 0 && i < from) continue;   // الرسالة 0 (النظام) تبقى دائما
        chat.push_back({msgs[i].role.c_str(), msgs[i].text.c_str()});
        total += msgs[i].role.size() + msgs[i].text.size();
    }
    std::vector<char> buf(total * 2 + 1024);
    int n = -1;
    // أولا قالب النموذج نفسه، وإن لم يُعرف نرجع إلى ChatML
    const char* names[2] = {tmpl.c_str(), "chatml"};
    for (const char* name : names) {
        n = llama_chat_apply_template(name, chat.data(), chat.size(), true, buf.data(), static_cast<int32_t>(buf.size()));
        if (n > static_cast<int>(buf.size())) {
            buf.resize(static_cast<size_t>(n) + 16);
            n = llama_chat_apply_template(name, chat.data(), chat.size(), true, buf.data(), static_cast<int32_t>(buf.size()));
        }
        if (n >= 0) break;
    }
    if (n < 0) return false;
    prompt.assign(buf.data(), static_cast<size_t>(n));
    return true;
}

bool tokenize(const llama_vocab* vocab, const std::string& text, std::vector<llama_token>& out) {
    out.assign(text.size() + 16, 0);
    int n = llama_tokenize(vocab, text.c_str(), static_cast<int32_t>(text.size()), out.data(),
                           static_cast<int32_t>(out.size()), true, true);
    if (n < 0) {
        out.assign(static_cast<size_t>(-n), 0);
        n = llama_tokenize(vocab, text.c_str(), static_cast<int32_t>(text.size()), out.data(),
                           static_cast<int32_t>(out.size()), true, true);
        if (n < 0) return false;
    }
    out.resize(static_cast<size_t>(n));
    return true;
}

}  // namespace

std::vector<ChatMsg> parseMessages(const std::string& raw) {
    std::vector<ChatMsg> out;
    size_t pos = 0;
    while (pos <= raw.size()) {
        size_t end = raw.find('\x1E', pos);
        if (end == std::string::npos) end = raw.size();
        std::string item = raw.substr(pos, end - pos);
        size_t cut = item.find('\x1F');
        if (cut != std::string::npos) out.push_back({item.substr(0, cut), item.substr(cut + 1)});
        pos = end + 1;
    }
    return out;
}

void Engine::initBackend() {
    if (g_backend) return;
    llama_log_set(logSink, nullptr);
    ggml_backend_load_all();   // يحمّل ggml-cpu-*.dll المناسب لمعالج الجهاز
    llama_backend_init();
    g_backend = true;
}

bool Engine::load(const std::string& path, int nctx, int threads, std::string& err) {
    unload();
    initBackend();
    if (ggml_backend_reg_count() == 0) {
        err = "ملفات المحرك (ggml-cpu-*.dll) غير موجودة بجانب البرنامج. أعد تثبيت البرنامج.";
        return false;
    }
    llama_model_params mp = llama_model_default_params();
    mp.n_gpu_layers = 0;
    model_ = llama_model_load_from_file(path.c_str(), mp);
    if (!model_) {
        err = "تعذر فتح ملف النموذج (GGUF). قد يكون الملف تالفا أو غير مدعوم.";
        return false;
    }
    llama_context_params cp = llama_context_default_params();
    cp.n_ctx = static_cast<uint32_t>(nctx);
    cp.n_batch = 512;
    cp.n_ubatch = 512;
    cp.n_threads = threads;
    cp.n_threads_batch = threads;
    ctx_ = llama_init_from_model(model_, cp);
    if (!ctx_) {
        llama_model_free(model_);
        model_ = nullptr;
        err = "ذاكرة غير كافية لإنشاء السياق. جرّب حجم سياق أصغر من الإعدادات.";
        return false;
    }
    vocab_ = llama_model_get_vocab(model_);
    nctx_ = static_cast<int>(llama_n_ctx(ctx_));
    nbatch_ = 512;
    tmpl_ = "chatml";
    const char* t = llama_model_chat_template(model_, nullptr);
    if (t && *t) tmpl_ = t;
    return true;
}

void Engine::unload() {
    if (ctx_) { llama_free(ctx_); ctx_ = nullptr; }
    if (model_) { llama_model_free(model_); model_ = nullptr; }
    vocab_ = nullptr;
    nctx_ = 0;
}

EngineInfo Engine::describe() const {
    EngineInfo i;
    if (!model_) return i;
    char desc[256] = {0};
    llama_model_desc(model_, desc, sizeof(desc));
    i.desc = desc;
    i.params = llama_model_n_params(model_);
    i.size = llama_model_size(model_);
    i.nctx = nctx_;
    return i;
}

int Engine::chat(const std::vector<ChatMsg>& msgs, float temperature, float topP, int topK, float repeat, int maxNew,
                 const std::function<bool(const std::string&)>& sink) {
    if (!model_ || !ctx_) return -1;
    stop_ = false;
    if (msgs.empty()) return -3;

    // قصّ أقدم الرسائل حتى يتسع السياق
    std::vector<llama_token> tokens;
    size_t from = 1;
    const int room = nctx_ - maxNew;
    for (;;) {
        std::string prompt;
        if (!render(tmpl_, msgs, from, prompt) || !tokenize(vocab_, prompt, tokens)) return -3;
        if (static_cast<int>(tokens.size()) <= room) break;
        if (from + 1 >= msgs.size()) return -2;   // لم يبق إلا النظام وآخر رسالة
        from++;
    }

    llama_memory_clear(llama_get_memory(ctx_), true);

    llama_sampler* smpl = llama_sampler_chain_init(llama_sampler_chain_default_params());
    if (repeat > 1.0f) llama_sampler_chain_add(smpl, llama_sampler_init_penalties(llama_vocab_n_tokens(vocab_), 64, repeat, 0.0f, 0.0f));
    if (temperature <= 0.01f) {
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    } else {
        if (topK > 0) llama_sampler_chain_add(smpl, llama_sampler_init_top_k(topK));
        llama_sampler_chain_add(smpl, llama_sampler_init_top_p(topP, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }

    int result = 0;

    // قراءة المطلب على دفعات
    for (size_t i = 0; i < tokens.size() && result == 0;) {
        int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(nbatch_), tokens.size() - i));
        if (llama_decode(ctx_, llama_batch_get_one(&tokens[i], n)) != 0) result = -4;
        i += static_cast<size_t>(n);
        if (stop_) { llama_sampler_free(smpl); return 0; }
    }

    std::string pending;
    int made = 0;
    int pos = static_cast<int>(tokens.size());
    char piece[256];
    while (result == 0 && made < maxNew && pos < nctx_ && !stop_) {
        llama_token tok = llama_sampler_sample(smpl, ctx_, -1);
        if (llama_vocab_is_eog(vocab_, tok)) break;
        int len = llama_token_to_piece(vocab_, tok, piece, sizeof(piece), 0, false);
        if (len > 0) pending.append(piece, static_cast<size_t>(len));
        made++;
        size_t ok = completeLength(pending);
        if (ok > 0) {
            bool keep = sink(pending.substr(0, ok));
            pending.erase(0, ok);
            if (!keep) break;
        }
        if (llama_decode(ctx_, llama_batch_get_one(&tok, 1)) != 0) { result = -4; break; }
        pos++;
    }
    llama_sampler_free(smpl);
    return result < 0 ? result : made;
}
