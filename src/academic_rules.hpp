#pragma once

#include <cstddef>

namespace teaching::detail {

// 上海大学公开本科手册档位。总评与绩点都按整数百分位存储。
struct GradeTier { int cutoff, points; };
inline constexpr GradeTier gradeTiers[]{
    {9000,400}, {8500,370}, {8200,330}, {7800,300}, {7500,270}, {7200,230},
    {6800,200}, {6600,170}, {6400,150}, {6000,100}, {0,0}
};

inline std::size_t gradeTier(int score) {
    for (std::size_t i = 0; i + 1 < sizeof(gradeTiers) / sizeof(*gradeTiers); ++i) {
        if (score >= gradeTiers[i].cutoff) return i;
    }
    return sizeof(gradeTiers) / sizeof(*gradeTiers) - 1;
}

}  // namespace teaching::detail
