// محرك الدردشة فوق llama.cpp (يقرأ ملفات GGUF)
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct llama_model;
struct llama_context;
struct llama_vocab;

struct ChatMsg {
    std::string role;
    std::string text;
};

struct EngineInfo {
    std::string desc;
    uint64_t params = 0;
    uint64_t size = 0;
    int nctx = 0;
};

// يكتبها main.cpp (سجل أخطاء المحرك)
void logLine(const std::string& line);

// "role\x1Ftext" مفصولة بـ \x1E
std::vector<ChatMsg> parseMessages(const std::string& raw);

class Engine {
public:
    Engine() = default;
    ~Engine() { unload(); }
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    bool load(const std::string& utf8Path, int nctx, int threads, std::string& err);
    void unload();
    bool loaded() const { return model_ != nullptr; }
    EngineInfo describe() const;
    void requestStop() { stop_ = true; }

    // يرجع عدد الرموز المولدة، أو سالبا عند الخطأ:
    // -1 غير محمل، -2 الرسالة أطول من السياق، -3 قالب المحادثة، -4 فشل فك الترميز
    int chat(const std::vector<ChatMsg>& msgs, float temperature, float topP, int topK, float repeat, int maxNew,
             const std::function<bool(const std::string&)>& sink);

private:
    static void initBackend();

    llama_model* model_ = nullptr;
    llama_context* ctx_ = nullptr;
    const llama_vocab* vocab_ = nullptr;
    int nctx_ = 0;
    int nbatch_ = 512;
    std::string tmpl_ = "chatml";
    std::atomic<bool> stop_{false};
};
