#pragma once
#include "SkeletonArtifact.h"

namespace TomCat {
    // Equivalent to sampling a full pose and selecting one local transform.
    // A null source samples the destination rig's own clip by bone index.
    BonePose SampleLocalBone(const SkeletonArtifact& rig, int bone,
                             const SkeletonArtifact* source, int clip, float seconds);
}
