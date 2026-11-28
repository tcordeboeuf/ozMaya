#pragma once
// Order of the deformer stack of a bone mesh (docs/theory/attachments.rst): the Oz deformers of a bone (tAttachment) sit at
// the tail of its stack, right above the visible shape, below every rig deformer (skinCluster, blendShape, cluster...).
// A tAttachment is a pass-through deformer kept on the mesh for its painted map, and its data comes from the tBone, which
// reads the final shape (worldMesh). A rig deformer placed below it would take its input from an Oz node tied to the solver
// graph: the rig would no longer evaluate on its own (solver off, evaluation manager).
//
// Maya appends a new deformer next to the shape by default, so a skinCluster / blendShape added to a bone that already has
// attachments lands below them. A node added callback (any geometryFilter, outside a file read) queues fem -boneStackOrder
// on idle, which moves the Oz deformers back to the tail (undoable, nothing in the undo queue when every stack is in order).
// A groupParts above a deformer moves with it. A scene opened with a stack out of order gets a warning, not a change.

#include <maya/MDGModifier.h>
#include <maya/MObject.h>

#include <string>
#include <vector>

namespace oz_bone_stack
{

struct Stack
{
    MObject                  shape;
    std::string              name;     // visible shape of the bone mesh
    std::vector<std::string> order;    // deformers, upstream -> downstream, as they are
};

// Bone meshes whose stack has a rig deformer below an Oz deformer
std::vector<Stack> plan();

// Queues in `mod` the connections putting every stack of plan() back in order (rig deformers first, Oz deformers last, each
// group in its current order). Returns the shapes changed.
std::vector<std::string> reorder(MDGModifier& mod);

// One warning per stack out of order (after a scene open)
void warnOutOfOrder();

// Node added callback on geometryFilter (plugin load / unload)
void installCallbacks();
void removeCallbacks();

} // namespace oz_bone_stack
