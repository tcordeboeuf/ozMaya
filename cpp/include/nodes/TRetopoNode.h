#pragma once

#include <maya/MPxNode.h>
#include <maya/MObject.h>
#include <maya/MTypeId.h>
#include <maya/MString.h>
#include <maya/MMatrix.h>
#include <maya/MFnMesh.h>
#include "OzMeshSurface.h"

#include <string>
#include <vector>

// tRetopo: the lighter copy of a mesh, border kept exactly (docs/theory/fat.rst "Retopo"). The topology is FROZEN: the 4 stored
// arrays (light triangles, 3 anchors + weights per light vertex, a lift per light vertex) are written by the command
// fem -retopo (OzRetopo.dll, oz_remesh_fixed_border), the compute only replays them (oz_retopo_apply) on the input mesh, so the
// light mesh follows the input and nothing is remeshed by a compute. Empty arrays = the input as it is (reversed or not).
// Inputs: inMesh (the full resolution mesh: the projection of a tFatProject, or any mesh, world cm after inMatrix), inRest (its rest
// shape, for the triangulation and the symmetry; absent = inMesh), inLiftLimit (per input vertex, the fat thickness above the
// minimum; absent = lift 0), inHitKind (the projection kind per input vertex, for the colour set of the light mesh).
// Sculpt (docs/theory/fat.rst "Sculpt"): a mesh of the light topology connected live, applied to the light mesh after the
// retopo (nothing connected = the light mesh as it is). Outputs: outMesh (the light mesh, sculpt included) and the closest point map that brings a map painted on the light mesh back to the input vertices.
class TRetopoNode : public MPxNode
{
public:
    TRetopoNode() = default;
    ~TRetopoNode() override = default;

    MStatus compute(const MPlug& plug, MDataBlock& data) override;

    static void*    creator();
    static MStatus  initialize();

    static MTypeId  typeId;
    static MString  typeName;

    // Inputs
    static MObject  aInMesh;                 // inMesh / imsh   full resolution mesh (object space, x inMatrix = world cm)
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

    // Outputs
    static MObject  aOutMesh;                // outMesh / omsh
    static MObject  aOutMapIdx;              // oMapIdx / omi    intArray, 3 light vertices per input vertex (closest point on the light mesh at rest)
    static MObject  aOutMapWeights;          // oMapWeights / omw  doubleArray, 3 per input vertex
    static MObject  aOutMapCount;            // oMapCount / omcn   light vertex count the map was built for

    // fem -retopo: remeshes the current input with the settings into the 4 data objects (the command sets them, undoable).
    // report: summary. needLift: the lift limit input is read (a fat), else lift 0.
    MStatus buildRetopo(MObject& faces, MObject& anchors, MObject& weights, MObject& lifts, std::string& report);
    // The rest shape in world cm (inRest x restMatrix, else inMesh x inMatrix), false when nothing is connected
    bool restPositions(std::vector<float>& out) const;
    // Number of input vertices (inMesh), 0 when not connected
    int  inputVertexCount() const;

private:
    MStatus computeMesh(MDataBlock& data);
    MStatus computeMap(MDataBlock& data);
    // Applies the connected sculpt to the light positions (world cm; `neutral` = the light mesh), appends to `warning`. False when
    // no sculpt applies.
    bool applySculpt(MDataBlock& data, MFnMesh& neutral, std::vector<double>& pos, std::string& warning);
    std::string m_lastWarning;
    oz_mesh_surface::Cache m_surface;     // triangulation of the rest shape, kept while polygons and positions do not change
    // closest point map key: sizes and a hash of the rest positions and of the stored topology
    std::string m_mapKey;
    std::vector<int>    m_mapIdx;
    std::vector<double> m_mapW;
    int                 m_mapCount = 0;
};
