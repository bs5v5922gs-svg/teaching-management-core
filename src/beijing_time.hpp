#pragma once

#include <chrono>
#include <ctime>
#include <stdexcept>
#include <string>

namespace teaching {

inline std::string beijingTimeNow() {
    using namespace std::chrono;
    // 固定使用 UTC+08:00，让两个入口采用相同的迟交与阅读时间口径。
    const auto beijing = time_point_cast<seconds>(system_clock::now() + hours(8));
    const auto timestamp = system_clock::to_time_t(beijing);
    std::tm date{};
    char output[20]{};
    if (::gmtime_r(&timestamp, &date) == nullptr ||
        std::strftime(output, sizeof(output), "%Y-%m-%d %H:%M:%S", &date) != 19) {
        throw std::runtime_error("could not format Beijing timestamp");
    }
    return output;
}

}  // namespace teaching
