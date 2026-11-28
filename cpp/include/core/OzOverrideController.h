#pragma once
// Maya side of the tOverrideController (docs/theory/overrides_and_probes.rst): aliases of the elements, owner lookup, and the
// two node callbacks that keep everything consistent without any command: the rename of a tAttributeOverride / tDampingProbe
// (alias + rules of the tSets) and the deletion of a tAttributeOverride (its element, alias and animation).

#include <maya/MObject.h>
#include <maya/MString.h>
#include <maya/MDGModifier.h>

#include <string>
#include <vector>

namespace oz_override_controller
{

// One element of a controller: overrideWeight[index] / overrideNode[index]
struct Slot { MObject controller; unsigned int index = 0; };

// Alias for a node name: namespace stripped, every character outside [A-Za-z0-9_] becomes '_', a leading digit gets 'o'
// in front. "crea1:contract-bras" -> "contract_bras".
std::string aliasBase(const std::string& nodeName);

// Alias for `base` that no attribute and no other alias of the controller uses: base, then base_1, base_2... The element
// `selfIndex` is ignored (its own alias does not count); pass UINT_MAX for a new element.
std::string uniqueAlias(const MObject& controller, const std::string& base, unsigned int selfIndex);

// Elements owned by an override (overrideNode[i] <- override.message), in every controller
std::vector<Slot> slotsOf(const MObject& overrideNode);

// The element of `controller` owned by `overrideNode`, -1 when none
int elementOf(const MObject& controller, const MObject& overrideNode);

// Alias of overrideWeight[index] ("" when none)
std::string aliasOf(const MObject& controller, unsigned int index);

// Sets the alias of element `index` from the current name of its override (no command: not recorded in the undo queue, the
// callbacks run again with the names swapped when a rename is undone). Returns the alias.
std::string refreshAlias(const MObject& controller, unsigned int index, const MObject& overrideNode);

// MNodeMessage callbacks (registered by plugin_main / TAttributeOverrideNode)
void installCallbacks();
void removeCallbacks();
void onOverrideAboutToDelete(MObject& node, MDGModifier& modifier, void* clientData);

} // namespace oz_override_controller
