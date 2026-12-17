// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace slopigment {
// Ink pressure scale. Contact is decided by the caller before this mapping.
struct PressureCurve {
    std::array<unsigned,3> points{205,512,922};
    bool fixed = false;
    bool valid() const {
        return points[0]>0 && points[2]<=1024 &&
               points[0]<points[1] && points[1]<points[2] &&
               points[1]-points[0]>=32 && points[2]-points[1]>=32;
    }
    unsigned apply(unsigned input) const {
        if (!input) return 0;
        if (fixed) return 1024;
        if (input>=1024) return 1024;
        if (!valid()) return input;
        constexpr unsigned targets[]={205,512,922,1024};
        unsigned lo=0,base=0;
        for (unsigned i=0;i<4;i++) {
            const unsigned hi=i==3?1024:points[i];
            if (input<=hi) {
                const auto span=hi-lo;
                return std::max(1u,base+((input-lo)*(targets[i]-base)+span/2)/span);
            }
            lo=hi;
            base=targets[i];
        }
        return 1024;
    }
};

class PressureTrial {
    std::array<unsigned,1025> counts{};
    unsigned total=0, count=0;
    bool missing=false;
public:
    PressureCurve candidate{};
    enum class Result { shortLine, unavailable, lowRange, next, ready };
    unsigned lines() const { return count; }
    void clearLine() { counts.fill(0); total=0; missing=false; }
    void add(unsigned raw,bool present) {
        if (count>=3) return;
        if (!present) { missing=true; return; }
        if (!raw || total>=65536) return;
        ++counts[std::min(raw,1024u)];
        ++total;
    }
    Result endLine() {
        if (count==3) return Result::ready;
        const bool lost=missing;
        const unsigned samples=total;
        unsigned middle=0,seen=0;
        while (middle<1024 && (seen+=counts[middle])<(total+1)/2) ++middle;
        clearLine();
        if (lost) return Result::unavailable;
        if (samples<5) return Result::shortLine;
        if ((count && middle<candidate.points[count-1]+32) ||
            middle>1024-(2-count)*32) return Result::lowRange;
        candidate.points[count++]=middle;
        return count==3?Result::ready:Result::next;
    }
};
} // namespace slopigment
