#pragma once

#include <cstdint>

namespace simapi {

/**
 * 二进制 injectData 的编号表。0 是空包。
 * 要加一种报文：在这里写下一个编号，再在下面定义对应的结构体。
 */
enum InjectBlobType : std::uint32_t {
    kInjectBlobNone = 0,
    kSteerBlobTypeId = 1,  // SteerBlob
};

struct SteerBlob {
    double headingDegDelta;
    double speedMps;
    double samples[4];
    std::int32_t sampleCount;
};

}  // namespace simapi
