#pragma once

// A glTF's own springs, VRM's `VRMC_springBone` 1.0, made a springs document.

#include "rawframe/animation/skeleton.h"
#include "rawframe/animation/springs.h"
#include "rawframe/base/bits128.h"
#include "rawframe/result/result.h"

#include <cgltf.h>
#include <cstddef>
#include <map>
#include <optional>

namespace rawframe::animation_import {

/// The springs `data` has for the skeleton, whose bones its nodes are by `bones`; none
/// where it has none. Refuses (`BadSource`) what the extension does not allow, or a chain
/// of nodes that are no joints of the skin.
[[nodiscard]] result::Result<std::optional<animation::Springs>>
springsOf(const cgltf_data& data,
          const std::map<const cgltf_node*, std::size_t>& bones,
          const animation::Skeleton& skeleton,
          base::Bits128 skeletonId);

} // namespace rawframe::animation_import
