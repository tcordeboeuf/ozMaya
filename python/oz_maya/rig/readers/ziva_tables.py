"""
ziva_tables.py - Maya-free tables shared by the Ziva readers (ziva.py through zBuilder, ziva_ma.py from a .ma file):
converted attributes, enum remaps and the empty description.
"""
# Maya field node types handled by zBuilder / FEMSolver (zBuilder.utils.mayaUtils.FIELD_TYPES)
FIELD_TYPES = ("airField", "dragField", "gravityField", "newtonField", "radialField", "turbulenceField",
               "uniformField", "vortexField")

# Ziva utility nodes with an Oz clone: Oz type and the input attributes renamed (Ziva short name -> Oz long name).
# Measured on Ziva 2.3: tPolyCombine gives the zPolyCombine points and topology bit-identical (inputs concatenated
# by increasing logical index), plus the UVs zPolyCombine drops.
ZIVA_UTILITY_CLONES = {"zPolyCombine": ("tPolyCombine", {"iply": "inputPoly"})}
# Ziva utility nodes the converter does not convert (left in the scene, reported)
ZIVA_UTILITY_OTHERS = ("zBoneWarp", "zHarmonicWarp", "zRBFWarp", "zWarpDisplay", "zIsoMesh", "zDelaunayTetMesh")

# zTissue.material -> tTissue.material (ours: 0 StVK, 1 NeoHookean, 2 Corotational, 3 Anisotropic)
ZIVA_TO_FEM_MATERIAL = {0: 0, 1: 2, 2: 1, 3: 3}

# Ziva attachmentMode: 0 none, 1 fixed, 2 sliding / ours: 0 fixed, 1 sliding. "none" has no Oz mode: it is read as
# ATTACHMENT_MODE_NONE, then disable_none_attachment turns it into a fixed attachment of envelope 0 (it does not pull)
ATTACHMENT_MODE_NONE = -1
_REMAP_TISSUE = {"material": lambda v: ZIVA_TO_FEM_MATERIAL[int(v)]}
_REMAP_ATTACHMENT = {"attachmentMode": lambda v: int(v) - 1 if int(v) > 0 else ATTACHMENT_MODE_NONE}


def disable_none_attachment(attrs):
    """An attachment of Ziva mode none: fixed with envelope 0 (kept, never pulls). True when it was one."""
    if attrs.get("attachmentMode") != ATTACHMENT_MODE_NONE:
        return False
    attrs["attachmentMode"] = 0
    attrs["envelope"] = 0.0
    return True

# Ziva attributes captured (same names on the Ziva and the FEMSolver nodes)
SOLVER_ATTRS = ["framesPerSecond", "substeps", "maxNewtonIterations", "stiffnessDamping", "massDamping",
                "collisionDetection", "integrator", "solver", "solverToleranceFactor", "gravityX", "gravityY", "gravityZ",
                "runupWeight", "affectInertialDamping", "affectSolverGravity", "affectRestShapeEnvelope",
                "affectRestScaleEnvelope", "affectPressureEnvelope", "affectSurfaceTensionEnvelope", "affectFiberExcitation"]
SOLVER_TRANSFORM_ATTRS = ["startFrame", "enable"]
TISSUE_ATTRS = ["material", "compressionResistance", "inertialDamping", "restScaleEnvelope", "pressureEnvelope",
                "surfaceTensionEnvelope", "collisions", "selfCollisions", "contactStiffness", "contactStiffnessExp",
                "contactSliding", "curvatureStiffnessMode", "enable", "collisionSets", "collisionVolume",
                "transverseAnisotropy"]
TET_ATTRS = ["tetSize", "maxResolution", "surfaceRefinement", "refinementPropagation", "fillInterior"]
CLOTH_ATTRS = ["enable", "bendRestAngle", "restScaleEnvelope", "pressureEnvelope", "surfaceTensionEnvelope",
               "inertialDamping", "collisions", "selfCollisions", "collisionSets", "hardContact", "contactStiffness",
               "contactStiffnessExp", "contactSliding"]
MATERIAL_ATTRS = ["youngsModulus", "youngsModulusExp", "poissonsRatio", "volumeConservation", "volumeConservationExp",
                  "massDensity", "tensileStiffness", "tensileStiffnessExp", "shearStiffness", "shearStiffnessExp",
                  "bendStiffness", "bendStiffnessExp", "curvatureStiffness", "curvatureStiffnessExp",
                  "clothMassDensity", "restScale", "pressure", "surfaceTension", "envelope"]
BONE_ATTRS = ["collisions", "collisionVolume", "contactStiffness", "contactStiffnessExp", "contactSliding",
              "collisionSets"]
ATTACH_ATTRS = ["stiffness", "stiffnessExp", "damping", "attachmentMode", "maintainOffset",
                "slidingMassFactor"]
FIBER_ATTRS = ["strength", "strengthExp", "contractionLimit", "excitation", "envelope", "enableMuscleGrowth",
               "muscleGrowthScale", "useLoaForMuscleGrowth"]
LOA_ATTRS = ["maxExcitation", "stretchBias", "posSensitivity", "velSensitivity", "accSensitivity"]
REST_SHAPE_ATTRS = ["envelope", "surfacePenalty", "surfacePenaltyExp"]
RIVET_ATTRS = ["envelope"]
FIELD_ADAPTOR_ATTRS = ["isNormal"]
SOLVER_XFORM_CHANNELS = ["tx", "ty", "tz", "rx", "ry", "rz", "sx", "sy", "sz"]


def _key_name(entity_id, attr):
    return "{}.{}".format(entity_id, attr)


def _new_description():
    # "solver": the first entry of "solvers" (filled by the readers, one entry per zSolver)
    return {"format_version": 2, "solver": {"id": "solver", "attrs": {}, "transform": None}, "solvers": [],
            "tissues": [], "cloths": [], "bones": [], "attachments": [], "rest_shapes": [], "rivets": [],
            "fields": [], "keys": {}}


def solver_id(name, taken=()):
    """Id of a solver entry: "solver:<name without namespace>", numbered on a clash (keys of its transform under
    "solverTransform:<name>"). Same ids as the rig solver nodes (serialize.solver_id)."""
    leaf = name.split("|")[-1].split(":")[-1] if name else "solver"
    base_id = "solver:" + (leaf or "solver")
    found, count = base_id, 1
    while found in taken:
        count += 1
        found = "{}_{}".format(base_id, count)
    return found


def bone_entry_id(description, mesh, solver):
    """Id of a bone entry: "bone:<mesh>", "bone:<mesh>@<solver id>" when the mesh is already a bone of another solver."""
    bone_id = "bone:" + mesh
    if any(b["id"] == bone_id for b in description["bones"]):
        bone_id = "{}@{}".format(bone_id, solver)
    return bone_id

# Runup of the rigs made before zSolver.runupWeight existed: attributes keyed by hand from a neutral value (start of
# the runup) to their working value. Folded into the solver runup: attribute -> (neutral value, zSolver affect flag)
_LEGACY_RUNUP = {"inertialDamping": (1.0, "affectInertialDamping"),
                 "restScaleEnvelope": (0.0, "affectRestScaleEnvelope"),
                 "pressureEnvelope": (0.0, "affectPressureEnvelope"),
                 "surfaceTensionEnvelope": (0.0, "affectSurfaceTensionEnvelope"),
                 "excitation": (0.0, "affectFiberExcitation")}
# Other hand-keyed solver attributes keep their keys (FEMSolver reads them every frame); any other attribute takes its
# value at the end of the animation (e.g. contactStiffness, read at the start frame only)
_LEGACY_KEYED_SOLVER = ("substeps", "stiffnessDamping", "massDamping", "gravityX", "gravityY", "gravityZ",
                        "maxNewtonIterations")
