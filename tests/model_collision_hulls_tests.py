"""The hulls of a Titanfall 2 model as the port reads them, on made up data."""

import math
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'modules/RePort/porting'), str(ROOT / 'foundation/scripts')]
from resource_model.bvh import encode_convex_leaf  # noqa: E402
from resource_model.collision import CollisionError, parse_source53_collision, source53_plane_error  # noqa: E402

CORNERS = [(0.0, 0.0, 0.0), (10.0, 0.0, 0.0), (0.0, 10.0, 0.0), (0.0, 0.0, 10.0)]
SLOPE = 1 / math.sqrt(3)
PLANES = [(0, 0, -1, 0), (0, -1, 0, 0), (-1, 0, 0, 0), (SLOPE, SLOPE, SLOPE, 10 * SLOPE)]
# The 2 faces and the 2 corners of each edge.
EDGES = [(0, 1, 0, 1), (0, 2, 0, 2), (1, 2, 0, 3), (0, 3, 1, 2), (1, 3, 1, 3), (2, 3, 2, 3)]


def model(spare=(), move=(0.0, 0.0, 0.0)):
    """A model whose only hull is a tetrahedron, and points that no edge of the hull uses."""
    place = lambda p: tuple(a + b for a, b in zip(p, move))  # noqa: E731
    return packed(
        [place(p) for p in [*CORNERS, *spare]],
        [(*normal, distance + sum(a * b for a, b in zip(normal, move))) for *normal, distance in PLANES],
        EDGES,
    )


def packed(points, planes, edges):
    out = bytearray(512)
    struct.pack_into('<4si', out, 0, b'IDST', 53)
    struct.pack_into('<2i', out, 160, 0, len(out))
    struct.pack_into('<2i', out, 460, len(out), 1)
    out += struct.pack('<5i', len(planes), len(planes), len(edges), len(points), 20)
    for plane in planes:
        out += struct.pack('<4f', *plane)
    for f, g, a, b in edges:
        out += struct.pack('<6f4B', *points[a], *(y - x for x, y in zip(points[a], points[b])), f, g, a, b)
    for point in points:
        out += struct.pack('<3f', *point)
    return bytes(out)


def folded(depth):
    """A cube whose top has a fold along its diagonal: 2 of its corners are this much lower."""
    low = 10.0 - depth
    points = [(x, y, z) for z in (0.0, 10.0) for x, y in ((0.0, 0.0), (10.0, 0.0), (10.0, 10.0), (0.0, 10.0))]
    points[4], points[6] = (0.0, 0.0, low), (10.0, 10.0, low)
    faces = [(0, 3, 2, 1), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7), (4, 5, 6), (4, 6, 7)]
    planes, sides = [], {}
    for number, face in enumerate(faces):
        a, b, c = (points[i] for i in face[:3])
        u, v = [y - x for x, y in zip(a, b)], [y - x for x, y in zip(a, c)]
        normal = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
        normal = [x / math.hypot(*normal) for x in normal]
        planes.append((*normal, sum(x * y for x, y in zip(normal, a))))
        for a, b in zip(face, face[1:] + face[:1]):
            sides.setdefault((min(a, b), max(a, b)), []).append(number)
    return points, packed(points, planes, [(*pair, *corners) for corners, pair in sides.items()])


class Hulls(unittest.TestCase):
    def read(self, data):
        error = source53_plane_error(data)
        (hull,) = parse_source53_collision(data, position_tolerance=error).sections
        self.assertGreater(len(encode_convex_leaf(hull, surface_index=0, position_tolerance=max(0.001, error)).data), 0)
        return hull, error

    def test_a_hull(self):
        hull, error = self.read(model())
        self.assertEqual((len(hull.vertices), len(hull.faces)), (4, 4))
        self.assertLess(error, 1e-6)

    def test_a_hull_far_from_the_origin(self):
        self.assertEqual(len(self.read(model(move=(12000.0, -9000.0, 4000.0)))[0].faces), 4)

    def test_an_unused_point_as_close_as_the_hulls_own_planes(self):
        hull, error = self.read(model(spare=[(2.0, 2.0, -0.0008)]))
        self.assertEqual(len(hull.vertices), 5)
        self.assertAlmostEqual(error, 0.0008, 5)

    def test_an_unused_point_outside_the_hull_is_refused(self):
        with self.assertRaisesRegex(CollisionError, 'cuts the reconstructed'):
            source53_plane_error(model(spare=[(2.0, 2.0, -0.5)]))

    def test_a_corner_outside_a_face_of_its_own_hull_stays_a_corner(self):
        """A stock Titanfall 2 duct has such a hull (0.08 units). Without it the whole model had no collision."""
        corners, data = folded(0.2)
        (hull,) = parse_source53_collision(data, position_tolerance=sys.float_info.max).sections
        self.assertEqual(set(hull.vertices), {struct.unpack('<3f', struct.pack('<3f', *p)) for p in corners})
        for *normal, distance in hull.planes:
            for corner in hull.vertices:
                self.assertLess(sum(a * b for a, b in zip(normal, corner)) - distance, 1e-4)
        self.assertGreater(len(encode_convex_leaf(hull, surface_index=0, position_tolerance=0.001).data), 0)


if __name__ == '__main__':
    unittest.main()
