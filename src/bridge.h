// OpenVI köprüsü: scripts/openvi_bridge.py'yi alt süreç olarak çalıştırır, istekleri sırayla gönderir.
// Yanıtların geri çağrıları ana iş parçacığında (Poll içinde) çalışır.
#pragma once
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "json.h"

struct BridgeSettings {
    std::wstring python = L"python";
    std::wstring script;       // openvi_bridge.py
    std::wstring openvi;       // OpenVI deposu (içinde openvi/ klasörü)
    std::wstring game, exe, keybank, cryptCfg;
};

struct BridgeResponse {
    bool ok = false;
    std::string error;
    json::Value head;
    std::vector<uint8_t> bin;
};

class Bridge {
public:
    using Callback = std::function<void(BridgeResponse&)>;
    ~Bridge() { Stop(); }

    bool Start(const BridgeSettings& s, const std::wstring& logFile);
    void Stop();
    // tag boş değilse, aynı etiketle bekleyen (henüz gönderilmemiş) eski istekler düşürülür.
    void Request(const std::string& cmd, const std::string& argsJson, Callback cb, const std::string& tag = "");
    // Hands over what has come, in order, but nothing more once `ms` have passed (0: all of it): the rest waits for the next frame.
    // Returns the milliseconds taken
    double Poll(double ms = 0);               // ana iş parçacığında her karede çağrılır

    enum State { Off, Starting, Ready, Failed };
    State state() const { return state_; }
    const std::string& error() const { return error_; }
    int archives() const { return archives_; }
    bool busy() const { return busy_ || !queueEmpty(); }
    std::string busyWhat() const { std::lock_guard<std::mutex> l(m_); return current_; }

private:
    struct Job { int id; std::string cmd, line, tag; Callback cb; };
    struct Done { Callback cb; BridgeResponse r; };
    bool queueEmpty() const { std::lock_guard<std::mutex> l(m_); return queue_.empty(); }
    void Loop();
    bool ReadLine(std::string& out);
    bool ReadBytes(uint8_t* p, size_t n);

    void* proc_ = nullptr; void* in_ = nullptr; void* out_ = nullptr; void* log_ = nullptr;
    std::thread th_;
    mutable std::mutex m_;
    std::condition_variable cv_;
    std::deque<Job> queue_;
    std::vector<Done> done_;
    std::atomic<State> state_{Off};
    std::atomic<bool> busy_{false}, quit_{false};
    std::string error_, current_;
    int archives_ = 0, nextId_ = 1;
    std::vector<uint8_t> rbuf_; size_t rpos_ = 0;
};
