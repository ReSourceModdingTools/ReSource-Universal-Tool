# SPDX-License-Identifier: GPL-3.0-or-later
"""The FK and IK pictures of the FK/IK Snapping panel: gray is the arm, orange is what you move."""
import bpy.utils.previews
import numpy as np

SIZE = 192
BONE, MOVED, PATH = (0.62, 0.64, 0.67), (1.0, 0.48, 0.1), (0.42, 0.44, 0.47)
SHOULDER, ELBOW, HAND = (0.14, 0.72), (0.46, 0.36), (0.82, 0.62)     # y points up
_pictures = None


class Canvas:
    def __init__(self):
        line = (np.arange(SIZE) + 0.5) / SIZE
        self.x, self.y = np.meshgrid(line, line)
        self.pixels = np.zeros((SIZE, SIZE, 4), np.float32)

    def paint(self, distance, color):
        """Fills where the distance to the shape is below 0, with soft edges."""
        cover = np.clip(0.5 - distance * SIZE, 0, 1)[..., None]
        self.pixels[..., :3] = self.pixels[..., :3] * (1 - cover) + np.array(color) * cover
        self.pixels[..., 3:] = np.maximum(self.pixels[..., 3:], cover)

    def disc(self, at, radius, color):
        self.paint(np.hypot(self.x - at[0], self.y - at[1]) - radius, color)

    def line(self, start, end, width, color, dashes=0):
        way = np.subtract(end, start)
        along = np.clip(((self.x - start[0]) * way[0] + (self.y - start[1]) * way[1]) / (way @ way), 0, 1)
        distance = np.hypot(self.x - start[0] - along * way[0], self.y - start[1] - along * way[1]) - width / 2
        if dashes:
            distance = np.where((along * dashes) % 1 < 0.6, distance, 1)
        self.paint(distance, color)

    def turn(self, at, radius, first, last, color):
        """An arc from 1 angle to the other, in degrees, with an arrow head."""
        angles = np.degrees(np.arctan2(self.y - at[1], self.x - at[0]))
        inside = (angles - first) % 360 < (last - first) % 360
        ring = np.abs(np.hypot(self.x - at[0], self.y - at[1]) - radius) - 0.012
        self.paint(np.where(inside, ring, 1), color)
        end = np.radians(last)
        tip = np.array((at[0] + radius * np.cos(end), at[1] + radius * np.sin(end)))
        ahead = np.array((-np.sin(end), np.cos(end)))
        self.arrow(tip, ahead, color)

    def arrow(self, at, ahead, color):
        u = (self.x - at[0]) * ahead[0] + (self.y - at[1]) * ahead[1]
        v = np.abs((self.x - at[0]) * -ahead[1] + (self.y - at[1]) * ahead[0])
        self.paint(np.maximum(-u, (v - (0.08 - u) * 0.6) * 0.86), color)

    def box(self, at, half, color):
        self.paint(np.maximum(np.abs(self.x - at[0]), np.abs(self.y - at[1])) - half, color)


def fk():
    canvas = Canvas()
    canvas.line(SHOULDER, ELBOW, 0.07, BONE)
    canvas.line(ELBOW, HAND, 0.07, BONE)
    canvas.turn(SHOULDER, 0.15, -20, 60, MOVED)
    canvas.turn(ELBOW, 0.15, 60, 140, MOVED)
    canvas.turn(HAND, 0.13, 0, 90, MOVED)
    for joint in (SHOULDER, ELBOW, HAND):
        canvas.disc(joint, 0.055, MOVED)
    return canvas.pixels


def ik():
    canvas = Canvas()
    canvas.line(SHOULDER, ELBOW, 0.07, BONE)
    canvas.line(ELBOW, HAND, 0.07, BONE)
    pole = (ELBOW[0], 0.1)
    canvas.line(ELBOW, pole, 0.02, PATH, dashes=4)
    for joint in (SHOULDER, ELBOW):
        canvas.disc(joint, 0.055, BONE)
    canvas.disc(pole, 0.05, MOVED)
    canvas.box(HAND, 0.075, MOVED)
    for ahead in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        canvas.arrow(np.add(HAND, np.multiply(ahead, 0.095)), ahead, MOVED)
    return canvas.pixels


def icon(name):
    """The number of a picture, 'fk' or 'ik', for template_icon."""
    global _pictures
    if _pictures is None:
        _pictures = bpy.utils.previews.new()
    if name not in _pictures:
        picture = _pictures.new(name)
        picture.image_size = SIZE, SIZE
        picture.image_pixels_float = {'fk': fk, 'ik': ik}[name]().ravel().tolist()
        picture.icon_size = SIZE, SIZE
        picture.icon_pixels_float = picture.image_pixels_float[:]
    return _pictures[name].icon_id


def register():
    pass


def unregister():
    global _pictures
    if _pictures is not None:
        bpy.utils.previews.remove(_pictures)
        _pictures = None
