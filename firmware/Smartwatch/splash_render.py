# ============================================================
# Arta-C - render splash (kapsul obat emas 3D + cincin + bokeh)
#
#   blender -b -P splash_render.py -- --out <dir> [--frames 30] [--samples 40] [--frame N]
#
# 480x560 (2x panel 240x280), rack-focus dari bokeh depan ke kapsul,
# kilau lampu menyapu permukaan emas. Bagian bawah dibiarkan gelap untuk
# tulisan "Arta-C" yang digambar firmware.
# ============================================================
import bpy, math, os, sys, random
from mathutils import Vector

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
def arg(k, d=None): return ARGS[ARGS.index(k) + 1] if k in ARGS else d
OUT = arg("--out", "/tmp/arta_splash")
N = int(arg("--frames", 30))
SAMPLES = int(arg("--samples", 40))
ONE = arg("--frame")
TAU = 2 * math.pi

bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
sc.render.engine = "CYCLES"
sc.cycles.samples = SAMPLES
sc.cycles.use_denoising = True
try: sc.cycles.denoiser = "OPENIMAGEDENOISE"
except Exception: pass
sc.cycles.max_bounces = 6
sc.cycles.glossy_bounces = 5
sc.cycles.caustics_reflective = False
sc.cycles.caustics_refractive = False
sc.render.resolution_x, sc.render.resolution_y = 480, 560
sc.render.resolution_percentage = 100
sc.render.fps = 15
sc.frame_start, sc.frame_end = 1, N
sc.render.image_settings.file_format = "PNG"
sc.render.image_settings.color_mode = "RGB"
try: sc.view_settings.view_transform = "Standard"
except Exception: pass
sc.view_settings.look = "None"
sc.view_settings.exposure = 0.0

# ---- world: almost black, warm
sc.world = bpy.data.worlds.new("w"); sc.world.use_nodes = True
bg = sc.world.node_tree.nodes["Background"]
bg.inputs[0].default_value = (0.012, 0.009, 0.003, 1); bg.inputs[1].default_value = 1.0

def srgb(h):
    h = h.lstrip("#"); c = [int(h[i:i + 2], 16) / 255 for i in (0, 2, 4)]
    f = lambda v: v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4
    return (f(c[0]), f(c[1]), f(c[2]), 1)

def setin(b, name, val):
    if name in b.inputs: b.inputs[name].default_value = val

def pbr(name, col, metal=0.0, rough=0.3, **kw):
    m = bpy.data.materials.new(name); m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    setin(b, "Base Color", srgb(col)); setin(b, "Metallic", metal); setin(b, "Roughness", rough)
    for k, v in kw.items(): setin(b, k.replace("_", " "), v)
    return m

def emissive(name, col, strength):
    m = bpy.data.materials.new(name); m.use_nodes = True
    nt = m.node_tree; nt.nodes.clear()
    e = nt.nodes.new("ShaderNodeEmission"); o = nt.nodes.new("ShaderNodeOutputMaterial")
    e.inputs[0].default_value = srgb(col); e.inputs[1].default_value = strength
    nt.links.new(e.outputs[0], o.inputs[0])
    return m

GOLD = pbr("gold", "#e2b04a", 1.0, 0.16)
GOLD_D = pbr("gold_d", "#8a6414", 1.0, 0.30)
PEARL = pbr("pearl", "#f4ecd6", 0.0, 0.18, Coat_Weight=0.8, Coat_Roughness=0.05)
FLOOR = pbr("floor", "#060402", 0.0, 0.10)

def link(o, col=None):
    (col or sc.collection).objects.link(o) if o.name not in (col or sc.collection).objects else None

def add(op, mat=None, smooth=True, **kw):
    op(**kw); o = bpy.context.active_object
    if mat: o.data.materials.append(mat)
    if smooth and o.type == "MESH":
        for p in o.data.polygons: p.use_smooth = True
    return o

# ---- kapsul: sumbu panjang = X
R, HALF = 0.46, 0.62
yaw = bpy.data.objects.new("yaw", None); sc.collection.objects.link(yaw)
tilt = bpy.data.objects.new("tilt", None); sc.collection.objects.link(tilt); tilt.parent = yaw
tilt.rotation_euler = (0, math.radians(-18), math.radians(8))
def part(sign, mat):
    cyl = add(bpy.ops.mesh.primitive_cylinder_add, mat, radius=R, depth=HALF, vertices=96, location=(sign * HALF / 2, 0, 0), rotation=(0, math.pi / 2, 0))
    sph = add(bpy.ops.mesh.primitive_uv_sphere_add, mat, radius=R, segments=96, ring_count=48, location=(sign * HALF, 0, 0))
    for o in (cyl, sph): o.parent = tilt
part(-1, GOLD); part(1, PEARL)
seam = add(bpy.ops.mesh.primitive_torus_add, GOLD_D, major_radius=R + 0.004, minor_radius=0.022, major_segments=96, minor_segments=16, rotation=(0, math.pi / 2, 0))
seam.parent = tilt
band = add(bpy.ops.mesh.primitive_torus_add, GOLD, major_radius=R + 0.002, minor_radius=0.018, major_segments=96, minor_segments=16, location=(-HALF * 1.0, 0, 0), rotation=(0, math.pi / 2, 0))
band.parent = tilt

# ---- cincin halo
rings = []
for i, (maj, mn, tx, ty) in enumerate(((1.38, 0.020, 74, 0), (1.55, 0.010, 66, 20))):
    r = add(bpy.ops.mesh.primitive_torus_add, GOLD, major_radius=maj, minor_radius=mn, major_segments=160, minor_segments=14,
            rotation=(math.radians(tx), math.radians(ty), 0))
    r.parent = tilt.parent if False else None
    rings.append(r)

# ---- lantai kaca gelap (pantulan)
add(bpy.ops.mesh.primitive_plane_add, FLOOR, size=40, location=(0, 0, -0.95))

# ---- bokeh
rnd = random.Random(11)
cols = ["#ffd54a", "#e0b84a", "#fff0b0", "#d49a00", "#ffffff"]
for i in range(80):
    near = i < 26
    if near:
        loc = (rnd.uniform(-1.9, 1.9), rnd.uniform(-5.6, -3.0), rnd.uniform(-0.6, 2.2)); r = rnd.uniform(0.006, 0.016)
    else:
        loc = (rnd.uniform(-8, 8), rnd.uniform(4, 13), rnd.uniform(-0.6, 6)); r = rnd.uniform(0.03, 0.10)
    s = add(bpy.ops.mesh.primitive_uv_sphere_add, emissive("sp%d" % i, rnd.choice(cols), rnd.uniform(2.0, 7.0)), radius=r, segments=10, ring_count=6, location=loc)

# ---- soft-box strip untuk pantulan emas
def strip(name, loc, size, rot, power, col="#fff2d0"):
    o = add(bpy.ops.mesh.primitive_plane_add, emissive(name, col, power), size=1, location=loc, rotation=rot)
    o.scale = size
    return o
strip("k1", (-3.4, 1.4, 2.2), (0.9, 3.4, 1), (math.radians(90), 0, math.radians(-35)), 6)
strip("k2", (3.8, 2.0, 1.6), (0.7, 3.0, 1), (math.radians(90), 0, math.radians(40)), 4, "#ffd890")
strip("k3", (0, 3.5, 3.6), (4.0, 0.6, 1), (math.radians(60), 0, 0), 5)
glint = strip("glint", (-4.5, -1.2, 0.8), (0.35, 3.2, 1), (math.radians(90), 0, math.radians(-20)), 22, "#fff6dc")

# lampu area lembut
def area(name, loc, energy, size, col=(1.0, 0.86, 0.6)):
    l = bpy.data.lights.new(name, "AREA"); l.energy = energy; l.size = size; l.color = col
    o = bpy.data.objects.new(name, l); sc.collection.objects.link(o); o.location = loc
    d = Vector((0, 0, 0.1)) - Vector(loc); o.rotation_euler = d.to_track_quat("-Z", "Y").to_euler()
    return o
area("key", (-3.0, -3.5, 3.5), 380, 3.0)
area("rim", (3.2, 3.0, 2.4), 520, 2.0, (1.0, 0.78, 0.45))
area("fill", (2.5, -4.0, 0.8), 70, 4.0, (0.9, 0.85, 0.75))

# ---- kamera
cam_d = bpy.data.cameras.new("cam"); cam = bpy.data.objects.new("cam", cam_d); sc.collection.objects.link(cam); sc.camera = cam
cam_d.lens = 85; cam_d.sensor_fit = "HORIZONTAL"; cam_d.sensor_width = 36
cam.location = (0, -8.4, 0.9)
cam.rotation_euler = (Vector((0, 0, 0.1)) - cam.location).to_track_quat("-Z", "Y").to_euler()
cam_d.shift_y = -0.22                      # objek naik ke bagian atas, bawah untuk tulisan
cam_d.dof.use_dof = True; cam_d.dof.aperture_fstop = 2.0

# ---- animasi
def key(obj, path, frame, val, idx=-1):
    setattr(obj, path, val) if idx < 0 else obj.__setattr__(path, val)
    obj.keyframe_insert(path, frame=frame, index=idx) if idx >= 0 else obj.keyframe_insert(path, frame=frame)

def ease(t): return t * t * (3 - 2 * t)
for f in range(1, N + 1):
    t = (f - 1) / (N - 1)
    sc.frame_set(f)
    e = ease(min(1, t / 0.85))
    yaw.rotation_euler = (0, 0, math.radians(-75 + 85 * e)); yaw.keyframe_insert("rotation_euler", frame=f)
    s = 0.72 + 0.28 * ease(min(1, t / 0.5)); yaw.scale = (s, s, s); yaw.keyframe_insert("scale", frame=f)
    yaw.location = (0, 0, 0.0 + 0.0);
    for i, r in enumerate(rings):
        sr = ease(min(1, max(0, (t - 0.08 * (i + 1)) / 0.5)))
        r.scale = (sr, sr, sr); r.keyframe_insert("scale", frame=f)
        r.rotation_euler = (math.radians((72 if i == 0 else 62) + 14 * t * (1 if i == 0 else -1)), math.radians((0 if i == 0 else 24) + 8 * t), math.radians(120 * t * (1 if i == 0 else -1)))
        r.keyframe_insert("rotation_euler", frame=f)
    cam_d.dof.focus_distance = 3.4 + (8.5 - 3.4) * ease(min(1, t / 0.55)); cam_d.dof.keyframe_insert("focus_distance", frame=f)
    glint.location = (-4.6 + 9.2 * ease(min(1, max(0, (t - 0.35) / 0.55))), -1.2, 0.8); glint.keyframe_insert("location", frame=f)

os.makedirs(OUT, exist_ok=True)
sc.render.filepath = os.path.join(OUT, "f_")
if ONE:
    sc.frame_set(int(ONE)); sc.render.filepath = os.path.join(OUT, "test.png")
    bpy.ops.render.render(write_still=True)
else:
    bpy.ops.render.render(animation=True)
print("SPLASH DONE")
