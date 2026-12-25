#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <chrono>
#include <iterator>
#include <windows.h>
#include <algorithm>
#include <cstring>

#include "bridge.h"
#include "ttpf.h"

static std::wstring Quoted(const std::wstring& s) { return L"\"" + s + L"\""; }

bool Bridge::Start(const BridgeSettings& s, const std::wstring& logFile) {
    Stop();
    quit_ = false; error_.clear(); state_ = Starting;
    SECURITY_ATTRIBUTES sa = {sizeof sa, nullptr, TRUE};
    HANDLE inR, inW, outR, outW;
    if (!CreatePipe(&inR, &inW, &sa, 0) || !CreatePipe(&outR, &outW, &sa, 1 << 20)) { error_ = "could not create pipes"; state_ = Failed; return false; }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);
    HANDLE log = CreateFileW(logFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

    // ortam: mevcut ortam + OpenVI ayarları
    std::map<std::wstring, std::wstring> env;
    if (wchar_t* blk = GetEnvironmentStringsW()) {
        for (wchar_t* p = blk; *p; p += wcslen(p) + 1) {
            std::wstring e = p; size_t eq = e.find(L'=', 1);
            if (eq != std::wstring::npos) env[e.substr(0, eq)] = e.substr(eq + 1);
        }
        FreeEnvironmentStringsW(blk);
    }
    auto set = [&](const wchar_t* k, const std::wstring& v) { if (!v.empty()) env[k] = v; };
    set(L"OPENVI_DIR", s.openvi); set(L"RPF9_GAME", s.game); set(L"RPF9_EXE", s.exe);
    set(L"RPF9_KEYBANK", s.keybank); set(L"RPF9_CRYPT_CFG", s.cryptCfg);
    env[L"PYTHONIOENCODING"] = L"utf-8"; env[L"PYTHONUTF8"] = L"1";
    std::wstring block;
    for (auto& [k, v] : env) { block += k + L"=" + v; block.push_back(0); }
    block.push_back(0);

    std::wstring cmd = Quoted(s.python) + L" -u " + Quoted(s.script);
    STARTUPINFOW si = {sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES; si.hStdInput = inR; si.hStdOutput = outW;
    si.hStdError = log != INVALID_HANDLE_VALUE ? log : GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end()); cmdBuf.push_back(0);
    BOOL ok = CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | BELOW_NORMAL_PRIORITY_CLASS,      // (see atlas::DecodeLoop)
                             block.data(), nullptr, &si, &pi);
    CloseHandle(inR); CloseHandle(outW);
    if (!ok) {
        CloseHandle(inW); CloseHandle(outR); if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        error_ = "Could not start Python (" + ttpf::Utf8(s.python) + "). Check the Python path in Settings.";
        state_ = Failed; return false;
    }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess; in_ = inW; out_ = outR; log_ = log != INVALID_HANDLE_VALUE ? log : nullptr;
    rbuf_.clear(); rpos_ = 0;
    th_ = std::thread([this] { Loop(); });
    return true;
}

void Bridge::Stop() {
    quit_ = true; cv_.notify_all();
    if (in_) { CloseHandle(in_); in_ = nullptr; }              // python stdin'in sonunu görür
    if (proc_) {
        if (WaitForSingleObject(proc_, 1500) == WAIT_TIMEOUT) TerminateProcess(proc_, 1);
    }
    if (th_.joinable()) th_.join();
    if (out_) { CloseHandle(out_); out_ = nullptr; }
    if (proc_) { CloseHandle(proc_); proc_ = nullptr; }
    if (log_) { CloseHandle(log_); log_ = nullptr; }
    std::lock_guard<std::mutex> l(m_);
    queue_.clear(); done_.clear();
    if (state_ != Failed) state_ = Off;
}

bool Bridge::ReadBytes(uint8_t* p, size_t n) {
    while (n) {
        if (rpos_ < rbuf_.size()) {
            size_t k = std::min(n, rbuf_.size() - rpos_);
            memcpy(p, rbuf_.data() + rpos_, k); rpos_ += k; p += k; n -= k;
            if (rpos_ == rbuf_.size()) { rbuf_.clear(); rpos_ = 0; }
            continue;
        }
        DWORD got = 0;
        if (n >= (1 << 16)) {                     // büyük yükü doğrudan hedefe oku
            if (!ReadFile((HANDLE)out_, p, (DWORD)std::min<size_t>(n, 1 << 24), &got, nullptr) || !got) return false;
            p += got; n -= got; continue;
        }
        rbuf_.resize(1 << 16);
        if (!ReadFile((HANDLE)out_, rbuf_.data(), (DWORD)rbuf_.size(), &got, nullptr) || !got) { rbuf_.clear(); return false; }
        rbuf_.resize(got); rpos_ = 0;
    }
    return true;
}

bool Bridge::ReadLine(std::string& out) {
    out.clear();
    for (;;) {
        if (rpos_ < rbuf_.size()) {
            auto b = rbuf_.begin() + rpos_;
            auto e = std::find(b, rbuf_.end(), (uint8_t)'\n');
            out.append(b, e);
            rpos_ = e - rbuf_.begin();
            if (e != rbuf_.end()) { rpos_++; if (rpos_ == rbuf_.size()) { rbuf_.clear(); rpos_ = 0; } return true; }
            rbuf_.clear(); rpos_ = 0;
        }
        rbuf_.resize(1 << 16); DWORD got = 0;
        if (!ReadFile((HANDLE)out_, rbuf_.data(), (DWORD)rbuf_.size(), &got, nullptr) || !got) { rbuf_.clear(); return false; }
        rbuf_.resize(got); rpos_ = 0;
    }
}

void Bridge::Loop() {
    // hazır mesajı
    std::string line;
    if (!ReadLine(line)) { error_ = "The Python bridge exited at once (details: openvi_bridge.log)."; state_ = Failed; return; }
    try {
        json::Value h = json::Parse(line);
        if (!h["ok"].boolean()) { error_ = h["error"].str("unknown error"); state_ = Failed; return; }
        archives_ = h["archives"].i32();
    } catch (std::exception& e) { error_ = std::string("could not read the bridge reply: ") + e.what() + " | " + line.substr(0, 200); state_ = Failed; return; }
    state_ = Ready;
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> l(m_);
            cv_.wait(l, [this] { return quit_ || !queue_.empty(); });
            if (quit_) return;
            job = std::move(queue_.front()); queue_.pop_front();
            current_ = job.cmd; busy_ = true;
        }
        Done d; d.cb = std::move(job.cb);
        DWORD w = 0;
        bool io = WriteFile((HANDLE)in_, job.line.data(), (DWORD)job.line.size(), &w, nullptr) && ReadLine(line);
        if (io) {
            try {
                d.r.head = json::Parse(line);
                d.r.ok = d.r.head["ok"].boolean();
                d.r.error = d.r.head["error"].str();
                size_t n = (size_t)d.r.head["bin"].i64();
                d.r.bin.resize(n);
                if (n && !ReadBytes(d.r.bin.data(), n)) io = false;
            } catch (std::exception& e) { d.r.ok = false; d.r.error = e.what(); }
        }
        busy_ = false;
        if (!io) {
            if (!quit_) { error_ = "The Python bridge exited (details: openvi_bridge.log)."; state_ = Failed; }
            d.r.ok = false; d.r.error = error_;
            std::lock_guard<std::mutex> l(m_); done_.push_back(std::move(d)); current_.clear();
            return;
        }
        std::lock_guard<std::mutex> l(m_); done_.push_back(std::move(d)); current_.clear();
    }
}

void Bridge::Request(const std::string& cmd, const std::string& argsJson, Callback cb, const std::string& tag) {
    std::lock_guard<std::mutex> l(m_);
    if (!tag.empty()) queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const Job& j) { return j.tag == tag; }), queue_.end());
    Job j; j.id = nextId_++; j.cmd = cmd; j.tag = tag; j.cb = std::move(cb);
    j.line = "{\"id\":" + std::to_string(j.id) + ",\"cmd\":" + json::Quote(cmd) + (argsJson.empty() ? "" : "," + argsJson) + "}\n";
    queue_.push_back(std::move(j));
    cv_.notify_one();
}

double Bridge::Poll(double ms) {
    const auto t0 = std::chrono::steady_clock::now();
    auto took = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(); };
    std::vector<Done> d;
    { std::lock_guard<std::mutex> l(m_); d.swap(done_); }
    size_t k = 0;
    while (k < d.size() && !(ms > 0 && k && took() > ms)) { if (d[k].cb) d[k].cb(d[k].r); k++; }
    if (k < d.size()) {
        std::lock_guard<std::mutex> l(m_);
        done_.insert(done_.begin(), std::make_move_iterator(d.begin() + k), std::make_move_iterator(d.end()));
    }
    return took();
}
