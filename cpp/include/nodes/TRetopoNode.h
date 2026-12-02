#pragma once

#include <maya/MPxDeformerNode.h>
#include <maya/MDGModifier.h>
#include <maya/MMessage.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MMatrix.h>
#include <maya/MFnMesh.h>
#include <maya/MIntArray.h>
#include <maya/MDoubleArray.h>
#include "OzMeshSurface.h"

#include <string>
#include <vector>

// tRetopo: the lighter copy of a mesh, border kept exactly (docs/theory/fat.rst "Retopo"). The topology is FROZEN: the 4 stored
// arrays (light triangles, 3 anchors + weights per light vertex, a lift per light vertex) are written by the command
// fem -retopo (OzRetopo.dll, oz_remesh_fixed_border), the compute only replays them (oz_retopo_apply) on the input mesh, so the
// light mesh follows the input and nothing is remeshed by a compute. Empty arrays = the input as it is (reversed or not).
// A deformer (docs/theory/fat.rst "Retopo"): input[0] / outputGeometry[0] put it in the stack of the mesh it feeds (the fat inner
// after the tFatProject, or the light copy of a plain mesh), outputGeometry[0] = outMesh. Deleting it (delete, fem -retopoRemove)
// puts back what it replaced: input[0] feeds the stack again, the tFatProject feeds the inner rest again, its maps come back to
// the projection resolution (one modifier with the delete, so one undo).
// Inputs: inMesh (the full resolution mesh: the projection of a tFatProject in the orientation of the outer; not connected = the
// input[0] geometry, a plain mesh; world cm after inMatrix), inRest (its rest
// shape, for the triangulation and the symmetry; absent = inMesh), inLiftLimit (per input vertex, the fat thickness above the
// minimum; absent = lift 0), inHitKind (the projection kind per input vertex, for the colour set of the light mesh).
// Sculpt (docs/theory/fat.rst "Sculpt"): a mesh of the light topology connected live, applied to the light mesh after the
// retopo (nothing connected = the light mesh as it is). Outputs: outMesh (the light mesh, sculpt included) and the closest point map that brings a map painted on the light mesh back to the input vertices.
class TRetopoNode : public MPxDeformerNode
{
public:
    TRetopoNode() = default;
    ~TRetopoNode() override;

    void    postConstructor() override;
    MStatus deform(MDataBlock& data, MItGeometry& iter, const MMatrix& localToWorld, unsigned int multiIndex) override;
    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs
    static MObject  aInMesh;                 // inMesh / imsh   full resolution mesh (object space, x inMatrix = world cm), else input[0]
    static MObject  aInMatrix;               // inMatrix / imx
    static MObject  aInRest;                 // inRest / irs    rest shape (triangulation, symmetry, closest point map)
    static MObject  aRestMatrix;             // restMatrix / rsm
    static MObject  aInLiftLimit;            // inLiftLimit / ill  doubleArray per input vertex (cm), empty = lift 0
    static MObject  aInHitKind;              // inHitKind / ihk    intArray per input vertex (OzFatHitKind)

    // Stored topology (the command writes them), hidden
    static MObject  aFaces;                  // retopoFaces / rtf    intArray, 3 per light triangle (input orientation)
    static MObject  aAnchors;                // retopoAnchors / rta  intArray, 3 input vertex indices per light vertex
    static MObject  aWeights;                // retopoWeights / rtw  doubleArray, 3 per light vertex
    static MObject  aLifts;                  // retopoLifts / rtl    doubleArray, cm per light vertex
    static MObject  aFeatureEdges;           // featureEdges / fte   intArray, vertex pairs of the input kept exactly

    // Settings of fem -retopo (the compute does not read them)
    static MObject  aRatio;                  // retopoRatio / rtr     input / light vertices
    static MObject  aMethod;                 // retopoMethod / rtm    qem / isotropic
    static MObject  aMinAngle;               // retopoMinAngle / rtn  deg, smallest face angle a qem collapse may create
    static MObject  aSymmetry;               // retopoSymmetry / rts  off / x / y / z / auto
    static MObject  aSymmetryCenter;         // retopoSymmetryCenter / rsc  cm
    static MObject  aSymmetryTolerance;      // retopoSymmetryTolerance / rst  cm

    // Sculpt: replace: lerp(light mesh, sculpt, weight); offset: pull_back_geo(neutral = the light mesh, simulated = sculptCapture,
    // sculpted = iSculpt), so the corrections follow a change of the input or of the settings. sculptCapture = the light mesh when the
    // sculpt was connected (fem -fatSculpt).
    static MObject  aSculpt;                 // iSculpt / isc
    static MObject  aSculptMatrix;           // iSculptMatrix / ism  <- sculpt worldMatrix
    static MObject  aSculptMode;             // sculptMode / scm  off / replace / offset
    static MObject  aSculptWeight;           // sculptWeight / scw
    static MObject  aSculptSmoothing;        // sculptSmoothing / scs  pull_back_geo smoothing passes (offset)
    static MObject  aSculptCapture;          // sculptCapture / scc  pointArray, world cm (stored)

    // Light mesh orientation: on = the faces reversed against the input (the fat inner: normals towards the targets)
    static MObject  aReverseNormals;         // reverseNormals / rvn
    // Compute backend of OzRetopo.dll / OzFatTools.dll: cpu (default) / gpu / auto (docs/theory/fat.rst)
    static MObject  aComputeBackend;         // computeBackend / cbk

    // The per-vertex maps of the node before it (docs/theory/fat.rst "Retopo"): painted here on the light mesh (paintable doubleArray,
    // one value per light vertex; empty = not painted), and given back to the node before at its resolution on oDepthMap... (the closest
    // point on the light mesh at rest of every input vertex), connected to its maps. fem -retopo takes them over (TRetopoNode::adoptMaps),
    // the delete gives them back (unwire). The closest point map never reads the input mesh: no plug cycle with a tFatProject.
    static const int kMapCount = 4;
    static const char* const kMapNames[kMapCount];      // depthMap, tensionMap, offsetMap, relaxMap
    static MObject  aMaps[kMapCount];
    static MObject  aOutMaps[kMapCount];                // oDepthMap / oTensionMap / oOffsetMap / oRelaxMap

    // Outputs
    static MObject  aOutMesh;                // outMesh / omsh  the light mesh (also on outputGeometry[0])

    // fem -retopo: remeshes the current input with the settings into the 4 data objects (the command sets them, undoable).
    // report: summary. needLift: the lift limit input is read (a fat), else lift 0.
    MStatus buildRetopo(MObject& faces, MObject& anchors, MObject& weights, MObject& lifts, std::string& report);
    // The rest shape in world cm (inRest x restMatrix, else inMesh x inMatrix), false when nothing is connected
    bool restPositions(std::vector<float>& out) const;
    // Number of input vertices (inMesh, else input[0]), 0 when not connected
    int  inputVertexCount() const;
    // The input mesh data: inMesh when connected, else input[0].inputGeometry
    MObject inputMesh() const;

    // Puts back what the node replaced into `mod`, before the node is deleted (its delete callback and fem -retopoRemove): the source of
    // input[0] feeds the stack again, the tFatProject (inMesh <- oProjected) the inner rest again, and every map it drives gets its
    // current value (the maps painted here, at the resolution of the node before). False when nothing was rewired.
    static bool unwire(const MObject& node, MDGModifier& mod);
    // Takes over the maps of the node before it (the source of input[0]: its attributes of the same names, of the input vertex count):
    // their current values carried to the light mesh by `anchors` / `weights` (3 per light vertex; empty = no topology, copied as they
    // are) are written on this node, and its oXxxMap drive them. Returns the number of maps written; `warning` names the maps skipped.
    static int adoptMaps(MDGModifier& mod, const MObject& node, const MIntArray& anchors, const MDoubleArray& weights,
                         std::string& warning);

private:
    static void onAboutToDelete(MObject& node, MDGModifier& modifier, void* clientData);
    MObject inputMesh(MDataBlock& data);
    MStatus computeMesh(MDataBlock& data);
    // The closest point map of the input vertices on the light mesh at rest (cached); false when there is no valid topology.
    // nRest: input vertex count at rest
    bool    closestMap(MDataBlock& data, unsigned int& nRest);
    MStatus computeMaps(MDataBlock& data);
    // Applies the connected sculpt to the light positions (world cm; `neutral` = the light mesh), appends to `warning`. False when
    // no sculpt applies.
    bool applySculpt(MDataBlock& data, MFnMesh& neutral, std::vector<double>& pos, std::string& warning);
    std::string m_lastWarning;
    MCallbackId m_deleteCallback = 0;
    oz_mesh_surface::Cache m_surface;     // triangulation of the rest shape, kept while polygons and positions do not change
    // closest point map key: sizes and a hash of the rest positions and of the stored topology
    std::string m_mapKey;
    std::vector<int>    m_mapIdx;
    std::vector<double> m_mapW;
    int                 m_mapCount = 0;
};
