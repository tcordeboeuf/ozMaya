#pragma once

// Painted maps of a deformer of a tissue chain. Since P2 of the combined fat (tPart / tSplit) every deformer deforms
// ONE mesh; deformed_transform tells which transform a geometry of a deformer starts from.

#include "GeoPayload.h"

#include <maya/MObject.h>
#include <maya/MDataBlock.h>

#include <string>
#include <vector>

namespace part_mapping {

// Full DAG path of the transform of the mesh deformed through geometry `index` of `deformer`
// ("" when the chain does not start from a mesh).
std::string deformed_transform(const MObject& deformer, unsigned int index);

// Payload-sized per-vertex map (positions.size() / 3) of a deformer's weightList[0]. The body is ONE mesh (the sim
// mesh of a multi-part body is a combined mesh, see docs/theory/fat.rst): no part logic.
// A map that stores no element is "unpainted" and keeps `unpainted`; unstored elements of a painted map read as the Maya
// default 1. Returns false (out filled with `unpainted`) when the map is not painted.
bool read_weights(MDataBlock& data, const MObject& weightListAttr,
                  const MObject& weightsAttr, const GeoPayload& payload, float unpainted,
                  std::vector<float>& out);

} // namespace part_mapping
