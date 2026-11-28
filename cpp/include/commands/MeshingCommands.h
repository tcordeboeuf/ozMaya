#pragma once

#include <vector>

#include <maya/MArgList.h>
#include <maya/MDagModifier.h>
#include <maya/MPxCommand.h>
#include <maya/MStringArray.h>
#include <maya/MSyntax.h>

// Commands of the meshing nodes (MeshingNodes.h), clones of the reference's (same flags, same outputs).
// Each creates its node and an output mesh at the world root
// (identity transform, initialShadingGroup) fed by the input worldMesh, and returns node, mesh, ...
//   femIsoMesh [-imv -ims -imr -imp -img -imm -imi -imI -imt -imT] [meshes]   (VegaFEM IsosurfaceMesher)
//   femDelaunayTetMesh [-dtq -dtt -dtT] [meshes]                             (VegaFEM TetMesher)
//   femPolyCombine [meshes]                                                  (live polyUnite)

class FemIsoMeshCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femIsoMesh"
    static void*   creator();
    static MSyntax newSyntax();
    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override { return m_mod.doIt(); }
    MStatus undoIt() override { return m_mod.undoIt(); }
    bool    isUndoable() const override { return true; }
    bool    hasSyntax() const override { return true; }
private:
    MDagModifier m_mod;
};

class FemDelaunayTetMeshCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femDelaunayTetMesh"
    static void*   creator();
    static MSyntax newSyntax();
    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override { return m_mod.doIt(); }
    MStatus undoIt() override { return m_mod.undoIt(); }
    bool    isUndoable() const override { return true; }
    bool    hasSyntax() const override { return true; }
private:
    MDagModifier m_mod;
};

class FemPolyCombineCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femPolyCombine"
    static void*   creator();
    static MSyntax newSyntax();
    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override { return m_mod.doIt(); }
    MStatus undoIt() override { return m_mod.undoIt(); }
    bool    isUndoable() const override { return true; }
    bool    hasSyntax() const override { return true; }
private:
    MDagModifier m_mod;
};

// femRetopo [-ratio -method -minAngle -symmetry -symmetryCenter -symmetryTolerance -keepFatCuts -keepUvSeams] mesh
// [mesh.e[...]]: a lighter static copy of a mesh at rest (world cm, world root, no history), border kept, feature
// edges (selected edges, fat cuts, UV seams) kept exactly, optional symmetry across a plane (OzRetopo.dll
// oz_remesh_fixed_border, docs/theory/fat.rst). Returns the new mesh.
class FemRetopoCommand : public MPxCommand
{
public:
    static const char* kCommandName;  // "femRetopo"
    static void*   creator();
    static MSyntax newSyntax();
    MStatus doIt(const MArgList& args) override;
    MStatus redoIt() override;
    MStatus undoIt() override;
    bool    isUndoable() const override { return true; }
    bool    hasSyntax() const override { return true; }
private:
    MStatus  run(const MArgList& args);
    // Kept for the redo (an MArgList kept after the doIt does not parse anymore): the flags with their values and type, and the
    // objects (given, else the selection) as selection strings
    struct Arg { char type; MString s; double d; };   // 's' string, 'b' bool, 'd' double
    std::vector<Arg> m_args;
    MStringArray     m_selection;
    MString  m_created;
};

namespace meshing_commands
{
    // fem -userTetMesh tissue tetMesh: a static copy of the tet mesh (world positions
    // baked, unlike the reference which loses the transform) feeds the tissue tTets.iTet. undoCmds receives the
    // MEL that restores the previous state; copyName the created copy.
    MStatus setUserTetMesh(const MString& tissue, const MString& tetMesh, MStringArray& undoCmds, MString& copyName);

    // fem -removeUserTetMesh tissue: disconnects tTets.iTet, the tissue goes back to
    // its generated tets (the copy stays in the scene, as in the reference).
    MStatus removeUserTetMesh(const MString& tissue, MStringArray& undoCmds);
}
