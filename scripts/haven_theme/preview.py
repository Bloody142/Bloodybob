"""Render the embedded gate meshes as the decoration inventory thumbnail."""
import bpy, struct, math
from pathlib import Path
from mathutils import Vector
root = Path(__file__).resolve().parents[2] / "assets/haven_seasons"
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)
mat = bpy.data.materials.new("Gate atlas")
mat.use_nodes = True
nodes = mat.node_tree.nodes
tex = nodes.new("ShaderNodeTexImage")
tex.image = bpy.data.images.load(str(root / "alloy.png"))
shader = nodes.get("Principled BSDF")
mat.node_tree.links.new(tex.outputs["Color"], shader.inputs["Base Color"])
shader.inputs["Metallic"].default_value = .45
shader.inputs["Roughness"].default_value = .35
def mesh(name, angle=0):
    data = (root / (name+".mesh")).read_bytes()
    _, n, _ = struct.unpack_from("<4sii",data)
    points = list(struct.iter_unpack("<3f",data[12:12+n*12]))
    uv = list(struct.iter_unpack("<2f",data[12+n*40:12+n*48]))
    m = bpy.data.meshes.new(name)
    m.from_pydata([(x,-z,y) for x,y,z in points],[],[(i,i+1,i+2) for i in range(0,n,3)])
    layer = m.uv_layers.new()
    for loop in m.loops:
        layer.data[loop.index].uv = uv[loop.vertex_index]
    obj = bpy.data.objects.new(name,m)
    bpy.context.collection.objects.link(obj)
    obj.rotation_euler.y = angle
    m.materials.append(mat)
mesh("housing")
mesh("rotor")
for i in [-3,-2,-1,0,1,2,3]:
    mesh("lock",i*math.tau/9)
bpy.ops.object.camera_add(location=(1.1,3.8,1.35))
camera = bpy.context.object
camera.rotation_euler = (Vector((0,0,-.05))-camera.location).to_track_quat("-Z","Y").to_euler()
camera.data.type = "ORTHO"
camera.data.ortho_scale = 1.65
scene = bpy.context.scene
scene.camera = camera
scene.render.engine = "BLENDER_EEVEE_NEXT"
for location,power,size in [((1,2,3),450,4),((-2,1,1),250,3)]:
    bpy.ops.object.light_add(type="AREA",location=location)
    light = bpy.context.object
    light.data.energy = power
    light.data.shape = "DISK"
    light.data.size = size
    light.rotation_euler = (-light.location).to_track_quat("-Z","Y").to_euler()
scene.render.resolution_x = 512
scene.render.resolution_y = 512
scene.render.resolution_percentage = 100
scene.render.film_transparent = True
scene.render.image_settings.file_format = "PNG"
scene.render.filepath = str(root/"gate_preview.png")
bpy.ops.render.render(write_still=True)
