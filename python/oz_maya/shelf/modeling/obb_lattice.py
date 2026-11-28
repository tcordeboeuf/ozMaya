"""
obb_lattice.py - Lattice fitted on the oriented bounding box of the selection (reference shelf: generate_lattice).
OBB code from https://obb.readthedocs.io/en/latest/index.html
"""
from math import sqrt

import maya.cmds as cmds
from maya import OpenMaya

# scipy is optional: only OBB.from_hull needs it
try:
    from scipy.spatial import ConvexHull

    hullMethod = True
except ImportError:
    hullMethod = False


def eigh(a, tol=1.0e-9):
    """
    Calculates the eigenValues and vectors using jacobi method.
    Code configured without numpy from http://goo.gl/U3m7nX

    Returns:
        (list of 3 floats) EigenValues
        (3x3 list of floats) EigenVectors

    Raises:
        None
    """
    # Find largest off-diag. element a[k][l]
    def maxElem(a):
        n = len(a)
        aMax = 0.0
        for i in range(n - 1):
            for j in range(i + 1, n):
                if abs(a[i][j]) >= aMax:
                    aMax = abs(a[i][j])
                    k = i
                    l = j
        return aMax, k, l

    # Rotate to make a[k][l] = 0
    def rotate(a, p, k, l):
        n = len(a)
        aDiff = a[l][l] - a[k][k]
        if abs(a[k][l]) < abs(aDiff) * 1.0e-36:
            t = a[k][l] / aDiff
        else:
            phi = aDiff / (2.0 * a[k][l])
            t = 1.0 / (abs(phi) + sqrt(phi ** 2 + 1.0))
            if phi < 0.0:
                t = -t
        c = 1.0 / sqrt(t ** 2 + 1.0)
        s = t * c
        tau = s / (1.0 + c)
        temp = a[k][l]
        a[k][l] = 0.0
        a[k][k] = a[k][k] - t * temp
        a[l][l] = a[l][l] + t * temp
        for i in range(k):      # Case of i < k
            temp = a[i][k]
            a[i][k] = temp - s * (a[i][l] + tau * temp)
            a[i][l] = a[i][l] + s * (temp - tau * a[i][l])
        for i in range(k + 1, l):  # Case of k < i < l
            temp = a[k][i]
            a[k][i] = temp - s * (a[i][l] + tau * a[k][i])
            a[i][l] = a[i][l] + s * (temp - tau * a[i][l])
        for i in range(l + 1, n):  # Case of i > l
            temp = a[k][i]
            a[k][i] = temp - s * (a[l][i] + tau * temp)
            a[l][i] = a[l][i] + s * (temp - tau * a[l][i])
        for i in range(n):      # Update transformation matrix
            temp = p[i][k]
            p[i][k] = temp - s * (p[i][l] + tau * p[i][k])
            p[i][l] = p[i][l] + s * (temp - tau * p[i][l])

    # Set limit on number of rotations
    n = len(a)
    maxRot = 5 * (n ** 2)

    p = [[1.0, 0.0, 0.0],
         [0.0, 1.0, 0.0],
         [0.0, 0.0, 1.0]]

    # Jacobi rotation loop
    for i in range(maxRot):

        aMax, k, l = maxElem(a)

        if aMax < tol:
            return [a[i][i] for i in range(len(a))], p

        rotate(a, p, k, l)
        
class OBB(object):
    """
    :class:`OBB` Oriented Bounding Box Class.

    Requires an input meshName.
    """

    meshName = None

    def __init__(self, meshName=None, method=0, selectedPoints=False):

        if not meshName:
            raise RuntimeError("No mesh set in class.")

        self.shapeName = self.getShape(meshName)
        self.fnMesh = self.getMFnMesh(self.shapeName)

        # Get data we need to calculate OBB.
        self.points = self.getPoints(self.fnMesh, selected=selectedPoints)
        self.triangles = self.getTriangles(self.fnMesh)

        if method == 0:
            eigenVectors, center, obb_extents = self.build_from_points()

        elif method == 1:
            eigenVectors, center, obb_extents = self.build_from_triangles()

        elif method == 2:
            eigenVectors, center, obb_extents = self.build_from_hull()

        else:
            raise RuntimeError(
                "Method unsupported! Please use 0(from_points),"
                " 1(from_triangles), or 2(from_hull)."
            )

        # Naturally aligned axis for x, y, z.
        self.eigenVectors = eigenVectors

        # Center point.
        self._center = center

        # Extents (length) of the bounding in x, y, z.
        self._obb_extents = obb_extents

        self.boundPoints = self.get_bounding_points()

        self._width = (self.boundPoints[1] - self.boundPoints[0]).length()
        self._height = (self.boundPoints[2] - self.boundPoints[0]).length()
        self._depth = (self.boundPoints[6] - self.boundPoints[0]).length()
        self._matrix = self.getMatrix()

    @property
    def width(self):
        """
        Property width of the bounding box.
        """
        return self._width

    @property
    def height(self):
        """
        Property height of the bounding box.
        """
        return self._height

    @property
    def depth(self):
        """
        Property depth of the bounding box.
        """
        return self._depth

    @property
    def volume(self):
        """
        Property volume of bounding box.
        """
        return self._width * self._height * self._depth

    @property
    def matrix(self):
        """
        Property matrix of the bounding box.
        """
        return self._matrix

    @property
    def center(self):
        """
        Property center of the bounding box.

        Returns:
            (OpenMaya.MVector)
        """
        return self._center

    @classmethod
    def from_points(cls, meshName=None):
        """
        Bounding box algorithm using vertex points.

        Raises:
            None

        Returns:
            (OBB Instance)
        """
        return cls(meshName=meshName, method=0)

    @classmethod
    def from_selected_points(cls, meshName=None):
        """
        Bounding box algorithm using selected vertex points.

        Raises:
            None

        Returns:
            (OBB Instance)
        """
        return cls(meshName=meshName, method=0, selectedPoints=True)

    @classmethod
    def from_triangles(cls, meshName=None):
        """
        Bounding box algorithm using triangles points.

        Raises:
            None

        Returns:
            (OBB Instance)
        """
        return cls(meshName=meshName, method=1)

    @classmethod
    def from_hull(cls, meshName=None):
        """
        Bounding box algorithm using triangles points.

        Raises:
            None

        Returns:
            (OBB Instance)
        """
        if not hullMethod:
            raise RuntimeError(
                "From hull method unavailable because "
                "scipy cannot be imported."
                "Please install it if you need it."
            )
        return cls(meshName=meshName, method=2)

    def create_bounding_box(self, meshName="bounding_GEO"):
        """
        Create the bounding box mesh.

        :param meshName(string): Name of created mesh.

        Raises:
            None

        Returns:
            (string) Cube Transform
        """
        obbCube = cmds.polyCube(constructionHistory=False, name="obb_GEO")[0]

        for ind, pnt in enumerate(self.boundPoints):
            cmds.xform("%s.vtx[%s]" % (obbCube, ind), translation=[pnt.x, pnt.y, pnt.z])

        return obbCube

    def getMatrix(self):
        """
        Gets the matrix representing the transformation of the bounding box.

        Raises:
            None

        Returns:
            (list of floats) Matrix
        """
        m = [
            (self.eigenVectors[1].x * self._obb_extents.y * 2),
            (self.eigenVectors[1].y * self._obb_extents.y * 2),
            (self.eigenVectors[1].z * self._obb_extents.y * 2),
            0.0,
            (self.eigenVectors[2].x * self._obb_extents.z * 2),
            (self.eigenVectors[2].y * self._obb_extents.z * 2),
            (self.eigenVectors[2].z * self._obb_extents.z * 2),
            0.0,
            (self.eigenVectors[0].x * self._obb_extents.x * 2),
            (self.eigenVectors[0].y * self._obb_extents.x * 2),
            (self.eigenVectors[0].z * self._obb_extents.x * 2),
            0.0,
            self._center.x,
            self._center.y,
            self._center.z,
            1.0,
        ]

        # Get the scale.
        mMat = OpenMaya.MMatrix()
        OpenMaya.MScriptUtil.createMatrixFromList(m, mMat)

        if mMat.det4x4() < 0:
            m[8] *= -1
            m[9] *= -1
            m[10] *= -1

        return m

    def get_bounding_points(self):
        """
        Gets the bounding box points from the build.

        Raises:
            None

        Returns:
            (list of MVectors) Bounding box points.
        """
        boundPoints = [
            (
                self._center
                - self.eigenVectors[0] * self._obb_extents.x
                + self.eigenVectors[1] * self._obb_extents.y
                + self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                - self.eigenVectors[0] * self._obb_extents.x
                + self.eigenVectors[1] * self._obb_extents.y
                - self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                + self.eigenVectors[0] * self._obb_extents.x
                + self.eigenVectors[1] * self._obb_extents.y
                + self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                + self.eigenVectors[0] * self._obb_extents.x
                + self.eigenVectors[1] * self._obb_extents.y
                - self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                + self.eigenVectors[0] * self._obb_extents.x
                - self.eigenVectors[1] * self._obb_extents.y
                + self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                + self.eigenVectors[0] * self._obb_extents.x
                - self.eigenVectors[1] * self._obb_extents.y
                - self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                - self.eigenVectors[0] * self._obb_extents.x
                - self.eigenVectors[1] * self._obb_extents.y
                + self.eigenVectors[2] * self._obb_extents.z
            ),
            (
                self._center
                - self.eigenVectors[0] * self._obb_extents.x
                - self.eigenVectors[1] * self._obb_extents.y
                - self.eigenVectors[2] * self._obb_extents.z
            ),
        ]

        return boundPoints

    def build_from_hull(self):
        """
        Test oriented bounding box algorithm using convex hull points.

        Raises:
            None

        Returns:
            EigenVectors(OpenMaya.MVector)
            CenterPoint(OpenMaya.MVector)
            BoundingExtents(OpenMaya.MVector)
        """
        npPointList = [
            [self.points[i].x, self.points[i].y, self.points[i].z]
            for i in range(self.points.length())
        ]

        try:
            hull = ConvexHull(npPointList)
        except NameError:
            raise RuntimeError(
                "From hull method unavailable because"
                " scipy cannot be imported."
                "Please install it if you need it."
            )

        indices = hull.simplices
        vertices = npPointList[indices]
        hullPoints = list(vertices.flatten())
        hullTriPoints = list(indices.flatten())

        hullArray = OpenMaya.MVectorArray()
        for ind in range(0, len(hullPoints), 3):
            hullArray.append(
                OpenMaya.MVector(
                    hullPoints[ind], hullPoints[ind + 1], hullPoints[ind + 2]
                )
            )

        triPoints = OpenMaya.MIntArray()
        for tri in range(len(hullTriPoints)):
            triPoints.append(tri)

        return self.build_from_triangles(points=hullArray, triangles=triPoints)

    def build_from_triangles(self, points=None, triangles=None):
        """
        Test oriented bounding box algorithm using triangles.

        :param points(OpenMaya.MVectorArray): points to represent geometry.
        :param triangles(OpenMaya.MIntArray): points to represent geometry.

        Raises:
            None

        Returns:
            EigenVectors(OpenMaya.MVector)
            CenterPoint(OpenMaya.MVector)
            BoundingExtents(OpenMaya.MVector)
        """
        if not points:
            points = self.points

        if not triangles:
            triangles = self.triangles

        mu = OpenMaya.MVector(0.0, 0.0, 0.0)
        mui = OpenMaya.MVector(0.0, 0.0, 0.0)

        Am, Ai = 0.0, 0.0
        cxx, cxy, cxz, cyy, cyz, czz = 0.0, 0.0, 0.0, 0.0, 0.0, 0.0

        for tInd in range(0, triangles.length(), 3):

            p = points[triangles[tInd]]
            q = points[triangles[tInd + 1]]
            r = points[triangles[tInd + 2]]

            mui = (p + q + r) / 3.0
            Ai = ((q - p) ^ (r - p)).length() * 0.5

            mu += mui * Ai
            Am += Ai

            # these bits set the c terms to Am*E[xx], Am*E[xy], Am*E[xz]....
            cxx += (9.0 * mui.x * mui.x + p.x * p.x + q.x * q.x + r.x * r.x) * (
                Ai / 12.0
            )
            cxy += (9.0 * mui.x * mui.y + p.x * p.y + q.x * q.y + r.x * r.y) * (
                Ai / 12.0
            )
            cxz += (9.0 * mui.x * mui.z + p.x * p.z + q.x * q.z + r.x * r.z) * (
                Ai / 12.0
            )
            cyy += (9.0 * mui.y * mui.y + p.y * p.y + q.y * q.y + r.y * r.y) * (
                Ai / 12.0
            )
            cyz += (9.0 * mui.y * mui.z + p.y * p.z + q.y * q.z + r.y * r.z) * (
                Ai / 12.0
            )

        mu /= Am

        cxx /= Am
        cxy /= Am
        cxz /= Am
        cyy /= Am
        cyz /= Am
        czz /= Am

        cxx -= mu.x * mu.x
        cxy -= mu.x * mu.y
        cxz -= mu.x * mu.z
        cyy -= mu.y * mu.y
        cyz -= mu.y * mu.z
        czz -= mu.z * mu.z

        # Covariance Matrix
        C = [[cxx, cxy, cxz], [cxy, cyy, cyz], [cxz, cyz, czz]]

        return self.build_from_covariance_matrix(cvMatrix=C)

    def build_from_points(self):
        """
        Bounding box algorithm using vertex points.

        Raises:
            None

        Returns:
            EigenVectors(OpenMaya.MVector)
            CenterPoint(OpenMaya.MVector)
            BoundingExtents(OpenMaya.MVector)
        """
        pointSize = float(self.points.length())

        mu = OpenMaya.MVector(0.0, 0.0, 0.0)
        # Calculate the average position of points.
        for p in range(int(pointSize)):
            mu += self.points[p] / pointSize

        cxx, cxy, cxz, cyy, cyz, czz = 0.0, 0.0, 0.0, 0.0, 0.0, 0.0
        for p in range(int(pointSize)):
            p = self.points[p]
            cxx += p.x * p.x - mu.x * mu.x
            cxy += p.x * p.y - mu.x * mu.y
            cxz += p.x * p.z - mu.x * mu.z
            cyy += p.y * p.y - mu.y * mu.y
            cyz += p.y * p.z - mu.y * mu.z
            czz += p.z * p.z - mu.z * mu.z

        # Covariance Matrix
        C = [[cxx, cxy, cxz], [cxy, cyy, cyz], [cxz, cyz, czz]]

        return self.build_from_covariance_matrix(cvMatrix=C)

    def build_from_covariance_matrix(self, cvMatrix=None):
        """
        Build eigen vectors from covariance matrix.

        :param matrix(list of lists): covariance matrix

        Raises:
            None

        Returns:
            None
        """
        # Calculate the natural axes by getting the eigen vectors.
        eigenValues, eigVec = eigh(cvMatrix)

        r = OpenMaya.MVector(eigVec[0][0], eigVec[1][0], eigVec[2][0])
        r.normalize()

        u = OpenMaya.MVector(eigVec[0][1], eigVec[1][1], eigVec[2][1])
        u.normalize()

        f = OpenMaya.MVector(eigVec[0][2], eigVec[1][2], eigVec[2][2])
        f.normalize()

        minim = OpenMaya.MVector(1e10, 1e10, 1e10)
        maxim = OpenMaya.MVector(-1e10, -1e10, -1e10)

        for i in range(self.points.length()):
            pnt = self.points[i]

            p_prime = OpenMaya.MVector(r * pnt, u * pnt, f * pnt)

            minim = OpenMaya.MVector(
                min(minim.x, p_prime.x),
                min(minim.y, p_prime.y),
                min(minim.z, p_prime.z),
            )
            maxim = OpenMaya.MVector(
                max(maxim.x, p_prime.x),
                max(maxim.y, p_prime.y),
                max(maxim.z, p_prime.z),
            )

        centerPoint = (maxim + minim) * 0.5
        m_ext = (maxim - minim) * 0.5

        R = OpenMaya.MVector(r.x, u.x, f.x)
        U = OpenMaya.MVector(r.y, u.y, f.y)
        F = OpenMaya.MVector(r.z, u.z, f.z)

        m_pos = OpenMaya.MVector(R * centerPoint, U * centerPoint, F * centerPoint)

        return [r, u, f], m_pos, m_ext

    def getTriangles(self, fnMesh):
        """
        Get the triangles indices.

        :param fnMesh (OpenMaya.MFnMesh): mesh function set.

        Raises:
            None

        Returns:
            (OpenMaya.MIntArray) indices of triangles.
        """
        triangleCounts = OpenMaya.MIntArray()
        triangleVertices = OpenMaya.MIntArray()

        fnMesh.getTriangles(triangleCounts, triangleVertices)

        return triangleVertices

    def getPoints(self, fnMesh, selected=False):
        """
        Get the points of each vertex.

        :param fnMesh (OpenMaya.MFnMesh): mesh function set.
        :param selected (bool): selected verts or not

        Raises:
            None

        Returns:
            (OpenMaya.MVectorArray) list of points.
        """
        mVecPoints = OpenMaya.MVectorArray()

        if selected:
            mSel = OpenMaya.MSelectionList()
            OpenMaya.MGlobal.getActiveSelectionList(mSel)
            mDagPath = OpenMaya.MDagPath()
            mComponents = OpenMaya.MObject()
            mSel.getDagPath(0, mDagPath, mComponents)
            if mComponents.isNull():
                return mVecPoints

            vertIter = OpenMaya.MItMeshVertex(mDagPath, mComponents)
            while not vertIter.isDone():
                mVecPoints.append(
                    OpenMaya.MVector(vertIter.position(OpenMaya.MSpace.kWorld))
                )
                vertIter.next()

        else:
            mPoints = OpenMaya.MPointArray()
            fnMesh.getPoints(mPoints, OpenMaya.MSpace.kWorld)

            for idx in range(mPoints.length()):
                mVecPoints.append(OpenMaya.MVector(mPoints[idx]))

        return mVecPoints

    def getMFnMesh(self, mesh):
        """
        Gets the MFnMesh of the input mesh.

        :param mesh (str): string name of input mesh.

        Raises:
            `RuntimeError` if not a mesh.
        Returns:
            (OpenMaya.MFnMesh) MFnMesh mesh object.
        """
        mSel = OpenMaya.MSelectionList()
        mSel.add(mesh)

        mDagMesh = OpenMaya.MDagPath()
        mSel.getDagPath(0, mDagMesh)

        try:
            fnMesh = OpenMaya.MFnMesh(mDagMesh)
        except Exception:
            raise RuntimeError("%s is not a mesh.")

        return fnMesh

    def getShape(self, node):
        """
        Gets the shape node from the input node.

        :param node (str): string name of input node

        Raises:
            `RuntimeError` if no shape node.
        Returns:
            (str) shape node name
        """
        if cmds.nodeType(node) == "transform":
            shapes = cmds.listRelatives(node, shapes=True)

            if not shapes:
                raise RuntimeError("%s has no shape" % node)

            return shapes[0]

        elif cmds.nodeType(node) == "mesh":
            return node


def create_lattice(meshes=None):
    """
    Create a 2x2x2 lattice on the selected meshes, aligned on their oriented bounding box (point method).
    :return: The lattice nodes [ffd, lattice, base].
    """
    meshes = meshes or cmds.ls(selection=True)
    if not meshes:
        raise RuntimeError("Nothing selected!")
    obb = OBB.from_points(meshes)
    cube = cmds.polyCube(constructionHistory=False, name="pointMethod_GEO")[0]
    cmds.xform(cube, matrix=obb.matrix)
    lattice = cmds.lattice(meshes, objectCentered=False, divisions=(2, 2, 2))
    cmds.matchTransform(lattice[1], cube)
    cmds.matchTransform(lattice[2], cube)
    cmds.delete(cube)
    return lattice
