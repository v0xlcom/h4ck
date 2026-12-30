"""Moves Claire: skin, tongue, teeth, eyes, lashes, brows and the head as a whole.

The steps from the model's result to the skin are those of NVIDIA's Audio2Face-3D SDK (animator.cpp, MIT license).
"""

import json
import os

import numpy as np
from pxr import Gf, Sdf, UsdGeom, Vt

HEAD = "/World/head_hi_model_published/char_model_hi/"
GROOM = "/World/groom_curves_published"
HAIRS = ("eyeLashes", "eyeBrows", "facialHair")  # These follow the skin. The rest only follows the head.
NECK = np.array([0.0, 131.0, -5.0], np.float32)  # The head turns around this point.


def rotation(x, y, z):
    """Degrees around the axes to a matrix for column vectors."""
    (a, b, c), (d, e, f) = np.cos(np.radians([x, y, z])), np.sin(np.radians([x, y, z]))
    turn_x = np.array([[1, 0, 0], [0, a, -d], [0, d, a]])
    turn_y = np.array([[b, 0, e], [0, 1, 0], [-e, 0, b]])
    turn_z = np.array([[c, -f, 0], [f, c, 0], [0, 0, 1]])
    return (turn_z @ turn_y @ turn_x).astype(np.float32)


def matrix(turn, move):
    """For USD, which has row vectors."""
    full = np.eye(4)
    full[:3, :3] = turn.T
    full[3, :3] = move
    return Gf.Matrix4d(full.tolist())


def best_fit(before, after):
    """The turn and move that bring the points before closest to after."""
    a, b = before.mean(axis=0), after.mean(axis=0)
    u, _, v = np.linalg.svd((before - a).T @ (after - b))
    flip = np.diag([1.0, 1.0, np.sign(np.linalg.det(v.T @ u.T))])
    turn = v.T @ flip @ u.T
    return turn, b - turn @ a


class Skin:
    """Normals of a mesh of quads, fast enough for every picture."""

    def __init__(self, faces, count):
        self.faces = faces
        corner = np.argsort(faces.ravel(), kind="stable")
        valence = np.bincount(faces.ravel(), minlength=count)
        first = np.concatenate([[0], np.cumsum(valence)[:-1]])
        slots = np.arange(valence.max())[None, :]
        # The faces around each vertex. The last entry, len(faces), has no direction.
        self.around = np.where(slots < valence[:, None], corner[np.minimum(first[:, None] + slots, len(corner) - 1)] // 4, len(faces))

    def around_only(self, vertices):
        """The same for some of the vertices."""
        part = Skin.__new__(Skin)
        used, where = np.unique(self.around[vertices], return_inverse=True)
        faces = used[used < len(self.faces)]
        part.faces = self.faces[faces]
        part.around = where.reshape(len(vertices), -1)  # The missing face is the largest number, so it stays the last.
        return part

    def normals(self, points):
        a, b, c, d = (points[self.faces[:, i]] for i in range(4))
        p, q = c - a, d - b
        flat = np.zeros((len(self.faces) + 1, 3), np.float32)
        flat[:-1, 0] = p[:, 1] * q[:, 2] - p[:, 2] * q[:, 1]
        flat[:-1, 1] = p[:, 2] * q[:, 0] - p[:, 0] * q[:, 2]
        flat[:-1, 2] = p[:, 0] * q[:, 1] - p[:, 1] * q[:, 0]
        total = flat[self.around[:, 0]]
        for i in range(1, self.around.shape[1]):
            total += flat[self.around[:, i]]
        total /= np.maximum(np.sqrt(np.einsum("ij,ij->i", total, total)), 1e-9)[:, None]
        return total


class Hair:
    """Short hairs: each one moves and turns like the piece of skin at its root."""

    def __init__(self, attribute, base, counts, skin, faces):
        self.attribute = attribute
        self.base = base
        first = np.concatenate([[0], np.cumsum(counts)[:-1]])
        self.curve = np.repeat(np.arange(len(counts)), counts)
        roots = nearest(base[first], skin)
        quad = np.zeros(len(skin), int)
        quad[faces.ravel()] = np.arange(faces.size) // 4
        self.corners = faces[quad[roots]]
        self.rest = self._frames(skin)

    def _frames(self, skin):
        a, b, c, d = (skin[self.corners[:, i]] for i in range(4))
        along = b + c - a - d
        along /= np.maximum(np.linalg.norm(along, axis=1, keepdims=True), 1e-9)
        out = np.cross(c - a, d - b)
        out /= np.maximum(np.linalg.norm(out, axis=1, keepdims=True), 1e-9)
        along -= out * np.sum(along * out, axis=1, keepdims=True)
        along /= np.maximum(np.linalg.norm(along, axis=1, keepdims=True), 1e-9)
        return (a + b + c + d) / 4, np.stack([along, out, np.cross(along, out)], axis=2)

    def follow(self, skin):
        """Where the points of these hairs are now."""
        old, before = self.rest
        new, after = self._frames(skin)
        turn = after @ before.transpose(0, 2, 1)
        moved = np.einsum("nij,nj->ni", turn[self.curve], self.base - old[self.curve]) + new[self.curve]
        return moved.astype(np.float32)


def nearest(points, skin):
    found = []
    for part in np.array_split(points, len(points) // 64 + 1):
        found.append(np.argmin(((part[:, None] - skin[None]) ** 2).sum(axis=2), axis=1))
    return np.concatenate(found)


class Head:
    def __init__(self, stage, folder):
        with open(os.path.join(folder, "model_config.json"), encoding="utf-8") as handle:
            self.config = config = json.load(handle)["config"]
        with np.load(os.path.join(folder, "model_data.npz")) as data:
            self.neutral = data["shapes_mean_skin"]
            self.tongue_neutral = data["shapes_mean_tongue"]
            self.tongue_shapes = data["shapes_matrix_tongue"].reshape(10, -1) * config["tongue_strength"]
            self.jaw = data["neutral_jaw"]
            self.eyes_closed = data["eye_close_pose_delta"]
            self.saccades = data["saccade_rot_matrix"]
            height = self.neutral[:, 1]
            level = (height - height.min()) / np.ptp(height)
            lower = 1 / (1 + np.exp(np.clip((level - config["face_mask_level"]) / config["face_mask_softness"], -50, 50)))
            strength = config["upper_face_strength"] * (1 - lower) + config["lower_face_strength"] * lower
            self.shapes = (data["shapes_matrix_skin"] * strength[None, :, None] * config["skin_strength"]).reshape(140, -1).astype(np.float32)
        # The shoulders stay where they are.
        part = np.clip((self.neutral[:, 1] - 126.5) / 9.5, 0, 1)
        self.share = (part * part * (3 - 2 * part))[:, None]

        mesh = UsdGeom.Mesh(stage.GetPrimAtPath(HEAD + "c_headWatertight_hi"))
        faces = np.array(mesh.GetFaceVertexIndicesAttr().Get()).reshape(-1, 4)
        self.skin = Skin(faces, len(self.neutral))
        self.points = mesh.GetPointsAttr()
        self.normals = mesh.GetNormalsAttr()
        drawn = np.array(self.points.Get(), np.float32)
        old = np.array(self.normals.Get(), np.float32)
        self.side = np.sign(np.sum(self.skin.normals(drawn)[faces.ravel()] * old))
        mesh.SetNormalsInterpolation(UsdGeom.Tokens.vertex)
        # Scalp, neck and shoulders hardly change their shape (less than 0.2 mm) and are left out.
        self.live = np.flatnonzero(np.abs(self.shapes).reshape(140, -1, 3).max(axis=(0, 2)) > 0.0015)
        self.live_skin = self.skin.around_only(self.live)
        self.live_shapes = self.shapes.reshape(140, -1, 3)[:, self.live].reshape(140, -1).copy()
        self.still_normals = self.skin.normals(self.neutral) * self.side

        self.tongue = UsdGeom.Mesh(stage.GetPrimAtPath(HEAD + "c_mouth_grp_hi/c_tongue_hi")).GetPointsAttr()
        self.teeth = self._transform(stage, HEAD + "c_mouth_grp_hi/c_bottomDenture_hi", "jaw")
        self.eyes = [stage.GetPrimAtPath(HEAD + f"{side}_eye_grp_hi").GetAttribute("xformOp:rotateZYX") for side in "rl"]
        self.hairs = []
        for name in HAIRS:
            curves = UsdGeom.BasisCurves(stage.GetPrimAtPath(f"{GROOM}/groom_curves_published/{name}"))
            attribute, base = self._still(curves.GetPointsAttr())
            self.hairs.append(Hair(attribute, base, np.array(curves.GetCurveVertexCountsAttr().Get(0)), drawn, faces))
        # The wet edge and the inner corner of the eyes lie on the lids.
        self.lids = []
        for name in ("l_tearline_hi", "r_tearline_hi", "l_caruncle_hi", "r_caruncle_hi"):
            attribute, base = self._still(UsdGeom.Mesh(stage.GetPrimAtPath(HEAD + name)).GetPointsAttr())
            self.lids.append((attribute, base, nearest(base, drawn)))
        self.drawn = drawn
        self.rigid = [self._transform(stage, HEAD + name, "head") for name in (
            "c_mouth_grp_hi", "c_topDenture_hi_stamp", "r_eye_grp_hi", "l_eye_grp_hi",
            "l_tearline_hi", "r_tearline_hi", "l_caruncle_hi", "r_caruncle_hi")]
        self.rigid.append(self._transform(stage, GROOM, "head"))

    @staticmethod
    def _still(attribute):
        times = attribute.GetTimeSamples()
        base = np.array(attribute.Get(times[0]) if times else attribute.Get(), np.float32)
        if times:
            attribute.Block()
        return attribute, base

    @staticmethod
    def _transform(stage, path, name):
        prim = UsdGeom.Xformable(stage.GetPrimAtPath(path))
        old = prim.GetOrderedXformOps()
        added = prim.AddTransformOp(opSuffix=name)
        prim.SetXformOpOrder([added] + old)
        added.Set(Gf.Matrix4d(1.0))
        return added

    def work(self, result, blink, gaze, tilt, shift):
        """result: 169 values of the model. blink: 0 to 1. gaze: degrees. tilt: degrees of the head. shift: cm.

        Only calculates, so that it can run while the picture before is drawn. show() takes what it returns.
        """
        skin = self.neutral.copy()
        skin[self.live] += (result[:140] @ self.live_shapes).reshape(-1, 3) + self.eyes_closed[self.live] * np.float32(blink)
        normals = self.still_normals.copy()
        normals[self.live] = self.live_skin.normals(skin) * self.side
        tongue = self.tongue_neutral + (result[140:150] @ self.tongue_shapes).reshape(-1, 3)
        jaw = self.jaw + result[150:165].reshape(5, 3) * self.config["lower_teeth_strength"]
        turn = rotation(*tilt)
        move = NECK - turn @ NECK + np.asarray(shift, np.float32)
        turned = skin + self.share * (skin @ (turn.T - np.eye(3, dtype=np.float32)) + move.astype(np.float32))
        normals += self.share * (normals @ (turn.T - np.eye(3, dtype=np.float32)))
        eyes = result[165:].reshape(2, 2) * self.config["eyeballs_strength"] + np.asarray(gaze)
        points = [(self.points, turned), (self.normals, normals), (self.tongue, tongue)]
        points += [(hair.attribute, hair.follow(skin)) for hair in self.hairs]
        points += [(attribute, base + skin[on] - self.drawn[on]) for attribute, base, on in self.lids]
        return [(attribute, value.astype(np.float32, copy=False)) for attribute, value in points], best_fit(self.jaw, jaw), (turn, move), eyes

    def show(self, work):
        points, jaw, whole, eyes = work
        with Sdf.ChangeBlock():
            for attribute, value in points:
                attribute.Set(Vt.Vec3fArray.FromNumpy(value))
            self.teeth.Set(matrix(*jaw))
            for op in self.rigid:
                op.Set(matrix(*whole))
            for eye, (x, y) in zip(self.eyes, eyes):
                eye.Set(Gf.Vec3f(float(x), float(y), 0.0))
