"""Create a disposable, synthetic device profile. Never install this in a game."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import zlib


def crc32c(data):
    value = 0xffffffff
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = (value >> 1) ^ (0x82f63b78 if value & 1 else 0)
    return "%08x" % (value ^ 0xffffffff)


def overrides(directory, manifest, file):
    source, = [directory / item["file"] for item in manifest['gpuIncludes']
               if item['path'].lower().endswith("\\" + file.lower() + ".ini")]
    result = {"Texture": [], "Shader": []}
    for kind, value in re.findall(r"^\[(Texture|Shader)Override[^\]]*\]\s*hash\s*=\s*([0-9a-f]+)",
                                  source.read_text(encoding="utf-8-sig"), re.M):
        result[kind].append(value)
    return result


def prepare(pack: Path, output: Path):
    root = output / ".vulkan-default-libraries"
    shutil.copytree(pack, root)
    path = root / "texture.json"
    meta = json.loads(path.read_bytes())
    stages = []
    meta['gpuShaderAliases'] = stages

    def compile_stage(name, source):
        file = output / name
        file.write_text("#version 450\n" + source, encoding="utf-8")
        binary = str(file) + '.spv'
        subprocess.run([os.getenv("GIBOX_GLSLANG", "glslangValidator"), "-V", "--target-env", "vulkan1.1",
                        str(file), "-o", binary], check=True, stdout=subprocess.DEVNULL)
        subprocess.run([os.getenv("GIBOX_SPIRV_VAL", "spirv-val"), "--target-env", "vulkan1.1", binary], check=True)
        data = Path(binary).read_bytes()
        return dict(entry='main', android=crc32c(data), crc32="%08x" % zlib.crc32(data), bytes=len(data),
                    evidence="synthetic regression fixture only")

    compile_stage("quad.vert", """
        void main(){
          vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
          gl_Position = vec4(2*p-1,0.0,1.0);
        }
    """)
    tracking = overrides(root, meta, 'tracking')
    assert (len(tracking['Texture']), len(tracking['Shader'])) == (9, 6)
    # Two presentation variants for the first PC shader and one unrelated pipeline.
    for i, shader in enumerate(tracking['Shader'] + [tracking['Shader'][0], None]):
        info = compile_stage(f"sample{i}.frag", """
            layout(set=0,binding=5) uniform sampler2D pictures[2];
            layout(location=0) out vec4 color;
            void main(){color=texture(pictures[1], vec2(0.5))*vec4(1.0,%s,1.0,1.0);}
        """ % ((i + 1) / 16))
        if shader:
            stages.append(dict(**info, pc=shader, textures=[dict(slot=0, set=0, binding=5, element=1, region="full")]))
    health = overrides(root, meta, "HealthBar")
    assert (len(health["Texture"]), len(health["Shader"])) == (1, 1)
    field = dict(slot=0, element=33, set=0, binding=7, byte=36, predicate="normalized-threshold",
                 orderEvidence="synthetic PC draw order fixture")
    for key, var in (("count", "barcount"), ("total", "total"), ("adjust", "bondoflifeactive"), ("active", "hpactive")):
        field[key] = "$\\global\\healthbar\\" + var
    for name, expr in (("bar", "b.ratio.y"), ("unrelated", "b.ratio.x")):
        info = compile_stage(name + ".frag", """
            layout(std140,set=0,binding=7) uniform Bar { vec4 pad[2]; vec4 ratio; } b;
            layout(location=0) out vec4 color;
            void main(){color=vec4(b.ratio.y,gl_FragCoord.x/32.0 <= %s ? 1.0:0.0,0,1);}
        """ % expr)
        if name == "bar":
            stages.append(dict(**info, pc=health["Shader"][0], textures=[], fields=[field]))
    # Require bond detection to go through a sampled slot of the synthetic HUD.
    for stage in stages:
        if stage["pc"] == tracking["Shader"][0]:
            stage["textures"][0]["observe"] = health["Texture"]
    # Index 9 deliberately has no rule. The last slot is the bond icon.
    textures = tracking["Texture"] + [None] + health["Texture"]
    for index, pc in enumerate(textures):
        if pc is None:
            continue
        data = bytes([index + 1, 255, 51, 255]) * 16
        meta["gpuTextureAliases"].append(dict(pc=pc, android=crc32c(data), width=4, height=4, mips=1, format=37,
                                              asset="offscreen", sha256=hashlib.sha256(data).hexdigest()))
    path.write_text(json.dumps(meta, ensure_ascii=False), encoding="utf-8")
