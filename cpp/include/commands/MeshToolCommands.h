#pragma once

#include <maya/MPxCommand.h>
#include <maya/MSyntax.h>
#include <maya/MDGModifier.h>
#include <maya/MDagPath.h>
#include <maya/MSelectionList.h>
#include <maya/MStringArray.h>

#include <vector>

namespace mesh_tool_commands
{
    // Mesh shapes of a selection list (a transform gives its first visible mesh shape), order kept,
    // duplicates removed; other objects skipped with a "<cmd>: object X is not a mesh" warning.
    std::vector<MDagPath> collectMeshes(const MSelectionList& sel, const MString& cmd);

    // Rest shape -pullBackGeo (fem -restShape -pullBackGeo): creates
    // "<sculpted>_rest_shape_corrective", a copy of the sculpted mesh at the world root with an
    // identity transform whose points are the sculpted corrections pulled back onto the neutral
    // shape (mesh_tools::pull_back_geo, world space). undoCmds receives the MEL that deletes it.
    MStatus pullBackRestShape(const MString& neutral, const MString& simulated, const MString& sculpted,
                              int smoothing, MStringArray& undoCmds, MString& result);

    // Regions of a mesh (mesh node or mesh data) separated by the cut edges, and the open ends of that path (vertices
    // where it neither closes nor reaches a border): mesh_tools::face_regions / open_cut_ends on its Maya topology.
    // Returns the region count; faceRegion / openEnds may be null.
    int cutRegions(const MObject& mesh, const std::vector<int>& cutEdges, std::vector<int>* faceRegion,
                   std::vector<int>* openEnds);
}

// Mesh inspection and proximity commands: clones of the reference tools, same flags and same results
// (behaviour measured on the reference solver). Geometry in MeshTools.h,
// meshes are read in world space (Maya cm).
//   femMeshCheck [-select] [-isolatedVertices ... -negativeVolume] [meshes]
//   femFindIntersections [-excludeSelf] [-excludeOthers] [meshes]           
//   femFindVerticesByProximity [-radius 0.25] mesh1 mesh2                    
//   femPaintAttachmentsByProximity [-min 0.5] [-max 2.0] tAttachment         
//   femPaintMaterialByProximity [-min 0.5] [-max 2.0] [-muscles] [-bones] [-reverse] tMaterial [targets]  (Oz)

// Checks meshes for problems. Returns the problem vertices (mesh.vtx[...]), or the mesh name when
// its volume is not positive; prints "<mesh> failed checks: -flag ..." per failing mesh.
class FemMeshCheckCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femMeshCheck"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};

// Returns the faces (mesh.f[...]) of the given meshes that intersect other faces.
class FemFindIntersectionsCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femFindIntersections"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};

// Returns the vertices of the first mesh within the radius of the surface of the second one.
class FemFindVerticesByProximityCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femFindVerticesByProximity"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    bool    isUndoable() const override { return false; }
    bool    hasSyntax()  const override { return true; }
};

// Repaints the source map (weightList[0]) of a tAttachment from the distance of each source
// vertex to the target surface: 1 up to -min, 0 from -max, linear in between. Undoable.
class FemPaintAttachmentsByProximityCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femPaintAttachmentsByProximity"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override;
    MStatus undoIt() override;
    bool    isUndoable() const override { return m_isUndoable; }
    bool    hasSyntax()  const override { return true; }

private:
    MDGModifier m_mod;
    bool        m_isUndoable = false;
};

// Repaints the weights of a tMaterial (every mesh it deforms, fats included) from the distance of each vertex to the
// muscles (tissues other than fats and cloths), the bones, or both (default), at rest in world space: 1 up to -min,
// 0 from -max, linear in between; -reverse paints 1 - w (far from the targets). Explicit target meshes after the
// tMaterial replace the scene bodies. The base material of a body (its first tMaterial) is refused. Undoable.
class FemPaintMaterialByProximityCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femPaintMaterialByProximity"

    static void*    creator();
    static MSyntax  newSyntax();

    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override;
    MStatus undoIt() override;
    bool    isUndoable() const override { return m_isUndoable; }
    bool    hasSyntax()  const override { return true; }

private:
    MDGModifier m_mod;
    bool        m_isUndoable = false;
};
