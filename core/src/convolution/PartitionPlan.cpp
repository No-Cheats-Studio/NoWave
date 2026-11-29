#include "convolution/PartitionPlan.h"

#include <algorithm>
#include <cstddef>

namespace nowave::convolution
{
PartitionPlan PartitionPlan::make(int irLength)
{
    PartitionPlan plan;
    plan.irLength = std::max(0, irLength);
    plan.headLength = std::min(kHeadLength, plan.irLength);

    for (std::size_t k = 0; k < kBlockSizes.size(); ++k)
    {
        const int blockSize = kBlockSizes[k];
        const int offset = 2 * blockSize;
        if (plan.irLength <= offset)
            break;
        const bool last = k + 1 == kBlockSizes.size();
        const int end = last ? plan.irLength : std::min(plan.irLength, 2 * kBlockSizes[k + 1]);
        const int partitions = (end - offset + blockSize - 1) / blockSize;
        plan.stages.push_back({ blockSize, offset, partitions });
    }
    return plan;
}

std::size_t PartitionPlan::floatsPerPath() const noexcept
{
    std::size_t floats = kHeadLength;
    for (const auto& stage : stages)
        floats += static_cast<std::size_t>(stage.partitions) * 2u
                  * static_cast<std::size_t>(stage.blockSize);
    return floats;
}
} // namespace nowave::convolution
