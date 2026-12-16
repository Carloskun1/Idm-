#pragma once

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>

namespace dcm_log_detail {

struct State {
    std::mutex mu;
    std::FILE* fp = nullptr;
    std::string path;
};

inline State& state()
{
    static State s;
    return s;
}

inline void formatTimestamp(char* buf, size_t n)
{
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    std::strftime(buf, n, "%Y-%m-%d %H:%M:%S", &tmv);
}

} // namespace dcm_log_detail

// Abre el registro persistente. Si rotateOld es true conserva el registro
// anterior como <path>.prev (util para diagnosticar cierres inesperados).
inline void dcmLogSetFile(const std::string& path, bool rotateOld = false)
{
    auto& st = dcm_log_detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.fp != nullptr) {
        std::fclose(st.fp);
        st.fp = nullptr;
    }
    st.path = path;
    if (rotateOld) {
        std::string prev = path + ".prev";
        std::remove(prev.c_str());
        std::rename(path.c_str(), prev.c_str());
    }
    st.fp = std::fopen(path.c_str(), "a");
    if (st.fp != nullptr)
        std::setvbuf(st.fp, nullptr, _IOLBF, 0);
}

inline void dcmLogInit(const std::string& path)
{
    dcmLogSetFile(path, true);
}

inline void dcmLogClose()
{
    auto& st = dcm_log_detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    if (st.fp != nullptr) {
        std::fclose(st.fp);
        st.fp = nullptr;
    }
}

inline void dcmLog(const char* fmt, ...)
{
    char msg[2048];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    char ts[32];
    dcm_log_detail::formatTimestamp(ts, sizeof(ts));
    auto& st = dcm_log_detail::state();
    std::lock_guard<std::mutex> lk(st.mu);
    std::printf("[DCM1DM][%s] %s\n", ts, msg);
    std::fflush(stdout);
    if (st.fp != nullptr) {
        std::fprintf(st.fp, "[DCM1DM][%s] %s\n", ts, msg);
        std::fflush(st.fp);
    }
}
