"""
interpolate.py - Transfer of per vertex maps and components from a stored source mesh to a target mesh.

Method (closest point + barycentric weights on the source surface)::

    1. the source mesh stored in the rig (world rest points, polygons) is placed by a point transform: an alignment
       of its bounding box on the target one (creature transfer: other proportions), or a mirror across an axis;
    2. every target vertex (world rest point of the target scene) is projected on the closest point of the placed
       source surface (MMeshIntersector, mesh data only: nothing is added to the scene);
    3. the value of a target vertex is the barycentric blend of the 3 source vertices of the triangle hit; a binary
       map (fiber end points, masks) takes the value of the closest of the 3 vertices instead.

Components (vertex of an attachment, CV of a rivet) are remapped to the target vertex closest to the placed source
point.

Same vertices (index correspondence): when the placed source points fall on the target points vertex for vertex (a side
modelled by mirroring the other one, same vertex order), the values are copied by vertex index, exactly, instead of the
projection above (index_correspondence; every host applies the same test).
"""
from ._maya import om

AXES = {"x": 0, "y": 1, "z": 2}


def align_transform(source_bbox, target_bbox):
    """
    Point transform mapping the source bounding box on the target one (center and scale per axis).
    :return: Function [x, y, z] -> [x, y, z].
    """
    centers, scales = [], []
    for axis in range(3):
        s_lo, s_hi = source_bbox[0][axis], source_bbox[1][axis]
        t_lo, t_hi = target_bbox[0][axis], target_bbox[1][axis]
        size = s_hi - s_lo
        scales.append((t_hi - t_lo) / size if size > 1e-9 else 1.0)
        centers.append(((s_lo + s_hi) * 0.5, (t_lo + t_hi) * 0.5))

    def transform(point):
        return [(point[a] - centers[a][0]) * scales[a] + centers[a][1] for a in range(3)]
    return transform


def mirror_transform(axis="x"):
    """Point transform mirroring across the plane orthogonal to an axis through the world origin."""
    index = AXES[axis.lower()]

    def transform(point):
        mirrored = list(point)
        mirrored[index] = -mirrored[index]
        return mirrored
    return transform


def identity_transform(point):
    return list(point)


# largest gap between a placed source point and the target point of its index, relative to the target bounding box diagonal
INDEX_TOLERANCE = 1e-5


def index_correspondence(source_points, target_points, transform=identity_transform, tolerance=INDEX_TOLERANCE):
    """True when each placed source point is on the target point of the same index (same count, gap within the tolerance
    times the diagonal of the target bounding box): the maps are then copied by vertex index."""
    if not source_points or len(source_points) != len(target_points):
        return False
    low = [min(p[a] for p in target_points) for a in range(3)]
    high = [max(p[a] for p in target_points) for a in range(3)]
    limit = tolerance * max(1e-9, sum((high[a] - low[a]) ** 2 for a in range(3)) ** 0.5)
    limit *= limit
    for source, target in zip(source_points, target_points):
        placed = transform(source)
        if sum((placed[a] - target[a]) ** 2 for a in range(3)) > limit:
            return False
    return True


def same_topology(source, target):
    """True when two mesh data (counts, connects) have the same polygons in the same vertex order, wherever they are."""
    return (len(source["points"]) == len(target["points"]) and list(source["counts"]) == list(target["counts"])
            and list(source["connects"]) == list(target["connects"]))


class IndexCorrespondence(object):
    """Correspondence of two meshes of the same topology: the values are copied by vertex index, the positions ignored."""

    def __init__(self, count):
        self.source_count = self.target_count = count
        self.distances = [0.0] * count

    def apply(self, values, binary=False, clamp=None):
        if clamp:
            return [min(max(v, clamp[0]), clamp[1]) for v in values]
        return list(values)

    def nearest_target(self, source_index):
        return source_index


class Correspondence(object):
    """
    Projection of the target vertices on a placed source mesh.
    :param source: Source mesh data (points, counts, connects).
    :param target_points: World rest points of the target mesh.
    :param transform: Point transform applied to the source points (align / mirror / identity).
    """

    def __init__(self, source, target_points, transform=identity_transform):
        points = om.MPointArray([om.MPoint(*transform(p)) for p in source["points"]])
        data = om.MFnMeshData().create()
        om.MFnMesh().create(points, source["counts"], source["connects"], parent=data)
        fn = om.MFnMesh(data)
        intersector = om.MMeshIntersector()
        intersector.create(data, om.MMatrix())
        self.source_count = len(source["points"])
        self.target_count = len(target_points)
        # per target vertex: ((i, j, k), (wi, wj, wk)), and its distance to the source surface
        self.samples = []
        self.distances = []
        triangles = {}
        for point in target_points:
            hit = intersector.getClosestPoint(om.MPoint(*point))
            self.distances.append(om.MPoint(hit.point).distanceTo(om.MPoint(*point)))
            key = (hit.face, hit.triangle)
            if key not in triangles:
                triangles[key] = fn.getPolygonTriangleVertices(hit.face, hit.triangle)
            u, v = hit.barycentricCoords
            self.samples.append((triangles[key], (u, v, max(0.0, 1.0 - u - v))))

    def apply(self, values, binary=False, clamp=None):
        """
        Values on the target mesh.
        :param values: Per vertex values on the source mesh.
        :param binary: Take the value of the closest triangle vertex instead of the blend.
        :param clamp: (low, high) bounds of the result, None to keep the blend as is.
        """
        result = []
        for (i, j, k), (wi, wj, wk) in self.samples:
            if binary:
                weights = ((wi, i), (wj, j), (wk, k))
                value = values[max(weights)[1]]
            else:
                value = wi * values[i] + wj * values[j] + wk * values[k]
                if clamp:
                    value = min(max(value, clamp[0]), clamp[1])
            result.append(value)
        return result

    def nearest_target(self, source_index):
        """
        Target vertex whose projection is the closest to a source vertex (component remap).
        :return: Target vertex index, None when no target vertex uses the source vertex.
        """
        best, best_weight = None, -1.0
        for target, (vertices, weights) in enumerate(self.samples):
            for vertex, weight in zip(vertices, weights):
                if vertex == source_index and weight > best_weight:
                    best, best_weight = target, weight
        return best


def nearest_point_index(point, points):
    """Index of the point of a list closest to a point."""
    best, best_distance = None, None
    for index, other in enumerate(points):
        distance = sum((a - b) ** 2 for a, b in zip(point, other))
        if best_distance is None or distance < best_distance:
            best, best_distance = index, distance
    return best
