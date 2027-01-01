#!/usr/bin/env python3
"""Export the shift number reader's model: the stock PARSeq checkpoint as one ONNX file.

The reader (src/libs/shifts/NumberReader.cpp, docs/shift-detection.md) reads jersey numbers with the scene text
recogniser PARSeq as its authors published it (https://github.com/baudm/parseq, Apache-2.0, weights
`parseq-bb5792a6.pt` of release v1.0.0). Nothing is trained or changed here. The script builds the upstream
model from an upstream checkout, loads the checkpoint strictly and writes the decode the reader uses as one
graph:

    image   float32 [batch, 3, 32, 128]   RGB, pixel / 127.5 - 1, rows top to bottom
    logits  float32 [batch, 3, 95]        the first three positions over [E] (end) and the 94 characters

The three positions are decoded as upstream's `PARSeq.forward(images, max_length=2)` decodes them: position by
position, each from the tokens chosen before it, and then one refinement pass over the three. Token 0 is the
end token, tokens 1 to 10 are the digits 0 to 9.

A developer runs this, once for a file that goes onto the project's release; no package holds it and no
program of the repository starts it. docs/shift-number-reader.json records the file it made.

What it needs
    An upstream checkout at revision 83abcc0522829c49a3a0932a95baf5c3c3f95465:
        git clone https://github.com/baudm/parseq && git -C parseq checkout 83abcc0522829c49a3a0932a95baf5c3c3f95465
    The script checks the nine upstream files it runs by their SHA-256.
    The checkpoint (95,392,675 bytes, checked by its SHA-256); it is fetched into torch's hub cache when it is
    not there.
    Python with torch, numpy, onnx and onnxruntime, and nothing else; Python 3.12 and 3.14 ran it. The
    upstream code also imports timm, pytorch_lightning and nltk; the script does not use them, installed or
    not. It puts three small stand-ins in their place: the ViT encoder written out with timm's parameter
    names, a plain module for LightningModule, and a dummy for the edit distance, which inference never calls.
    The checkpoint has to load with strict=True.
    Under a minute on a desktop and 1 GB of memory. No GPU.

Usage
    export_shift_number_reader.py --parseq-root PARSEQ --output shift-number-reader.onnx

Its output is byte-reproducible: the released file (95,708,748 bytes, SHA-256 d7ecb708ab84f93b...) came out
of ten exports in two environments, torch 2.11.0a0+git20b4c1f under Python 3.14.6 and torch 2.9.0a0+git09b3121
under Python 3.12.12, each with onnx 1.23.0. The two torch versions differ in the version text they write into
the file and in nothing else, and the script fixes that text. A torch that names or folds nodes differently
would write another file that computes the same thing: the script says whether it wrote the released bytes,
and the reader checks the file it fetches by its SHA-256, so another file is another asset. The export uses
torch's legacy exporter (dynamo=False), which torch has deprecated since 2.9.
"""
from __future__ import annotations

import argparse
import ctypes
import hashlib
import os
import sys
import types
import urllib.request
from pathlib import Path

# ONNX Runtime's package sends what a process runs to Microsoft unless this is set before it is imported
# (docs/user-storage.md).
os.environ["ORT_DISABLE_TELEMETRY"] = "1"

UPSTREAM_REPOSITORY = "https://github.com/baudm/parseq"
UPSTREAM_REVISION = "83abcc0522829c49a3a0932a95baf5c3c3f95465"
# The upstream files this script runs, as they are at that revision.
UPSTREAM_FILES = {
    "strhub/__init__.py": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "strhub/data/__init__.py": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "strhub/data/utils.py": "e0ac585e5b13bf59f7dcf1cb99e5f961dd645e223d08a6a8da1cbc0929fa7d7b",
    "strhub/models/__init__.py": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "strhub/models/base.py": "f16afe9498f5146c83aafd739aabde2ecb9920fc3901e7a61ceac2072ea83782",
    "strhub/models/parseq/__init__.py": "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
    "strhub/models/parseq/modules.py": "df134fb5b98ca7bff1d90112c601fe22ed5720d6a4f529340b3539ab6f969737",
    "strhub/models/parseq/system.py": "b1c1374a8e672b0929c1eb26ed0eee4da199bacec84602033c018d15357e400c",
    "strhub/models/utils.py": "81b47ba5f3b12f7d6cef3026c99837c28799742303f1141883822991f960dada",
}

CHECKPOINT_NAME = "parseq-bb5792a6.pt"
CHECKPOINT_URL = "https://github.com/baudm/parseq/releases/download/v1.0.0/parseq-bb5792a6.pt"
CHECKPOINT_BYTES = 95392675
CHECKPOINT_SHA256 = "bb5792a68e367476abca029cbf8699abc805f3d3dc7e57aae45c8ec4f7b7cd00"

# Upstream's configs/charset/94_full.yaml, configs/model/parseq.yaml and configs/main.yaml at that revision.
CHARSET = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~"
HYPERPARAMETERS = dict(
    charset_train=CHARSET, charset_test=CHARSET, max_label_length=25, batch_size=384, lr=7e-4, warmup_pct=0.075,
    weight_decay=0.0, img_size=[32, 128], patch_size=[4, 8], embed_dim=384, enc_num_heads=6, enc_mlp_ratio=4,
    enc_depth=12, dec_num_heads=12, dec_mlp_ratio=4, dec_depth=1, perm_num=6, perm_forward=True,
    perm_mirrored=True, decode_ar=True, refine_iters=1, dropout=0.1)

# The file this script wrote for the release, and the version text of the torch that wrote it.
RELEASED_SHA256 = "d7ecb708ab84f93b7c1227517b1aa15c9b7cfd153b4f01b24a50ea5e1548c62c"
PRODUCER_VERSION = "2.11.0"

INPUT_NAME, OUTPUT_NAME = "image", "logits"
INPUT_SHAPE = (3, 32, 128)
POSITIONS, TOKENS = 3, 95
OPSET = 17
# The operators of the exported graph: the 32 of the catalog's jersey reader, whose graph this one equals node
# for node. All are in the default ONNX domain, none is control flow, and TensorRT's own parser reads each.
KNOWN_OPERATORS = {
    "Add", "ArgMax", "Cast", "Concat", "Constant", "ConstantOfShape", "Conv", "CumSum", "Div", "Equal", "Erf",
    "Expand", "Gather", "Gemm", "Greater", "Identity", "LayerNormalization", "MatMul", "Mod", "Mul", "Range",
    "Reshape", "ScatterND", "Shape", "Slice", "Softmax", "Split", "Squeeze", "Sub", "Transpose", "Unsqueeze",
    "Where",
}


def sha256(path: Path) -> str:
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def check_upstream(root: Path) -> None:
    for name, expected in sorted(UPSTREAM_FILES.items()):
        path = root / name
        if not path.is_file():
            sys.exit(f"{path}: missing. --parseq-root must be a checkout of {UPSTREAM_REPOSITORY} "
                     f"at {UPSTREAM_REVISION}")
        if sha256(path) != expected:
            sys.exit(f"{path}: not the file of {UPSTREAM_REPOSITORY} at {UPSTREAM_REVISION}")


def checkpoint_path(argument: str | None) -> Path:
    import torch
    path = Path(argument).expanduser() if argument else Path(torch.hub.get_dir()) / "checkpoints" / CHECKPOINT_NAME
    if not path.exists():
        if argument:
            sys.exit(f"{path}: no such checkpoint")
        path.parent.mkdir(parents=True, exist_ok=True)
        partial = path.with_name(path.name + ".part")
        print(f"fetching {CHECKPOINT_URL}", flush=True)
        with urllib.request.urlopen(CHECKPOINT_URL, timeout=60) as source, partial.open("wb") as output:
            while block := source.read(1024 * 1024):
                output.write(block)
        if partial.stat().st_size != CHECKPOINT_BYTES or sha256(partial) != CHECKPOINT_SHA256:
            sys.exit(f"{partial}: what {CHECKPOINT_URL} sent is not the checkpoint this script is for")
        os.replace(partial, path)
    if path.stat().st_size != CHECKPOINT_BYTES or sha256(path) != CHECKPOINT_SHA256:
        sys.exit(f"{path}: not {CHECKPOINT_NAME} ({CHECKPOINT_BYTES} bytes, sha256 {CHECKPOINT_SHA256})")
    return path


def install_stand_ins() -> None:
    """Put stand-ins for timm, pytorch_lightning and nltk into sys.modules, whether they are installed or not.

    The encoder is timm's VisionTransformer as upstream configures it (no class token, no head, LayerNorm with
    eps 1e-6, exact GELU), with timm's parameter names, so the checkpoint loads strictly. Its attention has
    timm's two forms: `fused_attn` true is `scaled_dot_product_attention`, false is the same weights as
    q * scale, matmul, softmax, matmul.
    """
    import torch
    from torch import nn

    class PatchEmbed(nn.Module):
        def __init__(self, img_size, patch_size, in_chans, embed_dim, **_):
            super().__init__()
            self.num_patches = (img_size[0] // patch_size[0]) * (img_size[1] // patch_size[1])
            self.proj = nn.Conv2d(in_chans, embed_dim, kernel_size=tuple(patch_size), stride=tuple(patch_size))

        def forward(self, x):
            return self.proj(x).flatten(2).transpose(1, 2)

    class Attention(nn.Module):
        def __init__(self, dim, num_heads, qkv_bias):
            super().__init__()
            self.num_heads = num_heads
            self.head_dim = dim // num_heads
            self.scale = self.head_dim ** -0.5
            self.fused_attn = True
            self.qkv = nn.Linear(dim, dim * 3, bias=qkv_bias)
            self.proj = nn.Linear(dim, dim)

        def forward(self, x):
            B, N, C = x.shape
            qkv = self.qkv(x).reshape(B, N, 3, self.num_heads, self.head_dim).permute(2, 0, 3, 1, 4)
            q, k, v = qkv.unbind(0)
            if self.fused_attn:
                x = torch.nn.functional.scaled_dot_product_attention(q, k, v)
            else:
                q = q * self.scale
                attn = q @ k.transpose(-2, -1)
                attn = attn.softmax(dim=-1)
                x = attn @ v
            return self.proj(x.transpose(1, 2).reshape(B, N, C))

    class Mlp(nn.Module):
        def __init__(self, dim, hidden):
            super().__init__()
            self.fc1 = nn.Linear(dim, hidden)
            self.act = nn.GELU()
            self.fc2 = nn.Linear(hidden, dim)

        def forward(self, x):
            return self.fc2(self.act(self.fc1(x)))

    class Block(nn.Module):
        def __init__(self, dim, num_heads, mlp_ratio, qkv_bias):
            super().__init__()
            self.norm1 = nn.LayerNorm(dim, eps=1e-6)
            self.attn = Attention(dim, num_heads, qkv_bias)
            self.norm2 = nn.LayerNorm(dim, eps=1e-6)
            self.mlp = Mlp(dim, int(dim * mlp_ratio))

        def forward(self, x):
            x = x + self.attn(self.norm1(x))
            return x + self.mlp(self.norm2(x))

    class VisionTransformer(nn.Module):
        def __init__(self, img_size, patch_size, in_chans, embed_dim=768, depth=12, num_heads=12, mlp_ratio=4.,
                     qkv_bias=True, drop_rate=0., attn_drop_rate=0., drop_path_rate=0., embed_layer=PatchEmbed,
                     num_classes=0, global_pool="", class_token=False):
            super().__init__()
            if (drop_rate, attn_drop_rate, drop_path_rate, num_classes, global_pool, class_token) != (
                    0., 0., 0., 0, "", False):
                raise ValueError("The stand-in encoder is the stock PARSeq's only")
            self.patch_embed = embed_layer(img_size=img_size, patch_size=patch_size, in_chans=in_chans,
                                           embed_dim=embed_dim)
            self.pos_embed = nn.Parameter(torch.zeros(1, self.patch_embed.num_patches, embed_dim))
            self.blocks = nn.Sequential(*[Block(embed_dim, num_heads, mlp_ratio, qkv_bias) for _ in range(depth)])
            self.norm = nn.LayerNorm(embed_dim, eps=1e-6)

        def forward_features(self, x):
            x = self.patch_embed(x) + self.pos_embed
            return self.norm(self.blocks(x))

    class LightningModule(nn.Module):
        def save_hyperparameters(self, *args, **kwargs):
            pass

        @property
        def _device(self):
            return next(self.parameters()).device

        @property
        def device(self):
            return next(self.parameters()).device

    def module(name, **attributes):
        value = types.ModuleType(name)
        for key, item in attributes.items():
            setattr(value, key, item)
        sys.modules[name] = value

    def not_used(*args, **kwargs):
        raise RuntimeError("Only inference is exported")

    module("timm")
    module("timm.models")
    module("timm.models.vision_transformer", VisionTransformer=VisionTransformer, PatchEmbed=PatchEmbed)
    # Upstream initialises the weights through this; every one of them comes from the checkpoint.
    module("timm.models.helpers", named_apply=lambda function, module, **_: module)
    module("timm.optim", create_optimizer_v2=not_used)
    module("pytorch_lightning", LightningModule=LightningModule)
    module("pytorch_lightning.utilities")
    module("pytorch_lightning.utilities.types", EPOCH_OUTPUT=object, STEP_OUTPUT=object)
    module("nltk", edit_distance=not_used)


def build_model(parseq_root: Path, checkpoint: Path):
    """The upstream model with the stock weights, in evaluation mode."""
    import torch
    sys.dont_write_bytecode = True  # leave the checkout as it is
    install_stand_ins()
    sys.path.insert(0, str(parseq_root))
    from strhub.models.parseq.system import PARSeq
    if not Path(sys.modules[PARSeq.__module__].__file__).resolve().is_relative_to(parseq_root.resolve()):
        sys.exit("strhub was imported from somewhere else than --parseq-root")
    model = PARSeq(**HYPERPARAMETERS)
    state = torch.load(checkpoint, map_location="cpu", weights_only=True)
    model.load_state_dict(state, strict=True)
    model.eval()
    vocabulary = list(model.tokenizer._itos[:-2])
    if len(vocabulary) != TOKENS or vocabulary != ["[E]", *CHARSET] or vocabulary[:11] != ["[E]", *"0123456789"]:
        sys.exit("Unexpected PARSeq tokenizer")
    if (model.eos_id, model.bos_id, model.pad_id) != (0, 95, 96) or model.head.out_features != TOKENS:
        sys.exit("Unexpected PARSeq token ids")
    if not model.decode_ar or model.refine_iters != 1 or len(model.decoder.layers) != 1:
        sys.exit("Unexpected PARSeq decoding mode")
    return model


def three_positions(model):
    """Upstream's `forward(images, max_length=2)` with nothing left for the exporter to guess.

    The statements are those of strhub/models/parseq/system.py:95-152 for three steps, written as
    scripts/prepare_player_models.py writes them for the catalog's reader, so that the two graphs have the same
    nodes. Three things differ from upstream and change no value. The encoder runs its explicit attention form:
    TensorRT 10.3 can read the graph the fused form exports and still compute other encoder values. The token
    of each step is taken with [:, 0, :]: upstream's squeeze() exports a conditional whose branches differ in
    rank. And the refinement's query mask is a copy: upstream changes the one mask it has in place, which also
    changes the content mask, and a decoder of one layer never reads the content mask.
    """
    import torch

    class ThreePositions(torch.nn.Module):
        def __init__(self, module):
            super().__init__()
            self.model = module

        def forward(self, images):
            module = self.model
            attentions = [block.attn for block in module.encoder.blocks]
            try:
                for attention in attentions:
                    attention.fused_attn = False
                memory = module.encode(images)
            finally:
                for attention in attentions:
                    attention.fused_attn = True
            batch = images.shape[0]
            steps = POSITIONS
            queries = module.pos_queries[:, :steps].expand(batch, -1, -1)
            mask = torch.triu(torch.full((steps, steps), float("-inf"), device=images.device), 1)
            target = torch.full((batch, steps), module.pad_id, dtype=torch.long, device=images.device)
            target[:, 0] = module.bos_id
            logits = []
            for index in range(steps):
                end = index + 1
                decoded = module.decode(target[:, :end], memory, mask[:end, :end],
                                        tgt_query=queries[:, index:end], tgt_query_mask=mask[index:end, :end])
                prediction = module.head(decoded)
                logits.append(prediction)
                if end < steps:
                    target[:, end] = prediction[:, 0, :].argmax(-1)
            logits = torch.cat(logits, dim=1)
            query_mask = mask.clone()
            query_mask[torch.triu(torch.ones(steps, steps, dtype=torch.bool, device=images.device), 2)] = 0
            bos = torch.full((batch, 1), module.bos_id, dtype=torch.long, device=images.device)
            target = torch.cat([bos, logits[:, :-1].argmax(-1)], dim=1)
            padding = (target == module.eos_id).int().cumsum(-1) > 0
            decoded = module.decode(target, memory, mask, padding, tgt_query=queries,
                                    tgt_query_mask=query_mask[:, :target.shape[1]])
            return module.head(decoded)

    return ThreePositions(model).eval()


def formula_inputs(count: int):
    """Inputs made from a formula: each a 128x32 picture of eight-bit values, scaled as the scan scales."""
    import numpy as np
    n, c, y, x = np.meshgrid(np.arange(count, dtype=np.uint32), np.arange(3, dtype=np.uint32),
                             np.arange(32, dtype=np.uint32), np.arange(128, dtype=np.uint32), indexing="ij")
    value = ((x * np.uint32(73856093)) ^ (y * np.uint32(19349663)) ^ (c * np.uint32(83492791))
             ^ (n * np.uint32(2654435761)))
    value ^= value >> np.uint32(13)
    value *= np.uint32(0x5BD1E995)
    value ^= value >> np.uint32(15)
    noise = (value & np.uint32(255)).astype(np.uint8)
    ramp = ((3 * x + 5 * y + 64 * c + 37 * n) & np.uint32(255)).astype(np.uint8)
    pixels = np.where((n % 3 == 0), noise, np.where(n % 3 == 1, ramp, (noise // 2 + ramp // 2).astype(np.uint8)))
    return pixels.astype(np.float32) / np.float32(127.5) - np.float32(1.0)


def export(model, output: Path) -> None:
    import onnx
    import torch
    wrapped = three_positions(model)
    exemplar = torch.zeros((2, *INPUT_SHAPE), dtype=torch.float32)
    with torch.inference_mode():
        torch.onnx.export(wrapped, (exemplar,), str(output), input_names=[INPUT_NAME], output_names=[OUTPUT_NAME],
                          opset_version=OPSET, dynamo=False, external_data=False,
                          dynamic_axes={INPUT_NAME: {0: "batch"}, OUTPUT_NAME: {0: "batch"}})
    # torch writes its own version into the file, and that is all that differs between the files torch 2.9.0
    # and 2.11.0 write. With the one field fixed, either writes the released file.
    graph = onnx.load(str(output), load_external_data=False)
    if graph.producer_name != "pytorch":
        sys.exit(f"Unexpected producer {graph.producer_name!r}")
    graph.producer_version = PRODUCER_VERSION
    output.write_bytes(graph.SerializeToString(deterministic=True))


def check(model, output: Path) -> None:
    """The file keeps the graph rules of the player models and computes what the upstream model computes."""
    import numpy as np
    import onnx
    import onnxruntime as ort
    import torch
    graph = onnx.load(str(output), load_external_data=False)
    onnx.checker.check_model(graph)
    if [(o.domain, o.version) for o in graph.opset_import] != [("", OPSET)]:
        sys.exit("The graph imports another operator set")
    operators = {node.op_type for node in graph.graph.node}
    if any(node.domain not in ("", "ai.onnx") for node in graph.graph.node) or not operators <= KNOWN_OPERATORS:
        sys.exit(f"The graph has operators the catalog reader's graph lacks: {sorted(operators - KNOWN_OPERATORS)}")
    if graph.functions or any(attribute.type in (onnx.AttributeProto.GRAPH, onnx.AttributeProto.GRAPHS)
                              for node in graph.graph.node for attribute in node.attribute):
        sys.exit("The graph has a subgraph or a function")
    if any(tensor.data_location == onnx.TensorProto.EXTERNAL for tensor in graph.graph.initializer):
        sys.exit("The graph keeps weights outside the file")

    def declared(value):
        tensor = value.type.tensor_type
        return value.name, tensor.elem_type, [d.dim_value if d.HasField("dim_value") else d.dim_param
                                              for d in tensor.shape.dim]

    initializers = {tensor.name for tensor in graph.graph.initializer}
    graph_inputs = [declared(value) for value in graph.graph.input if value.name not in initializers]
    graph_outputs = [declared(value) for value in graph.graph.output]
    if graph_inputs != [(INPUT_NAME, onnx.TensorProto.FLOAT, ["batch", *INPUT_SHAPE])]:
        sys.exit(f"The graph's input changed: {graph_inputs}")
    if (len(graph_outputs) != 1 or graph_outputs[0][:2] != (OUTPUT_NAME, onnx.TensorProto.FLOAT)
            or graph_outputs[0][2][2] != TOKENS):
        sys.exit(f"The graph's output changed: {graph_outputs}")

    options = ort.SessionOptions()  # as hm::onnx::Session opens a CPU session
    options.use_deterministic_compute = True
    options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
    options.inter_op_num_threads = 1
    options.intra_op_num_threads = max(1, len(os.sched_getaffinity(0)) - 1)
    session = ort.InferenceSession(str(output), options, providers=["CPUExecutionProvider"])
    if [(value.name, value.type, value.shape) for value in session.get_inputs()] != [
            (INPUT_NAME, "tensor(float)", ["batch", *INPUT_SHAPE])]:
        sys.exit("ONNX Runtime reads another input")
    if [(value.name, value.type, value.shape) for value in session.get_outputs()] != [
            (OUTPUT_NAME, "tensor(float)", ["batch", POSITIONS, TOKENS])]:
        sys.exit("ONNX Runtime reads another output")

    wrapped = three_positions(model)
    pictures = formula_inputs(11)
    worst = 0.0
    for batch, first in ((1, 0), (2, 1), (8, 3)):
        value = np.ascontiguousarray(pictures[first:first + batch])
        with torch.inference_mode():
            upstream = model(torch.from_numpy(value), max_length=2).numpy()
            traced = wrapped(torch.from_numpy(value)).numpy()
        actual = session.run([OUTPUT_NAME], {INPUT_NAME: value})[0]
        if upstream.shape != (batch, POSITIONS, TOKENS) or actual.shape != upstream.shape:
            sys.exit(f"Output shape mismatch at batch {batch}")
        for name, candidate in (("the wrapper", traced), ("ONNX Runtime", actual)):
            if not np.isfinite(candidate).all() or not np.allclose(candidate, upstream, atol=1e-4, rtol=5e-4):
                sys.exit(f"{name} does not compute what the upstream model computes, batch {batch}")
            if (candidate.argmax(-1) != upstream.argmax(-1)).any():
                sys.exit(f"{name} chooses other tokens than the upstream model, batch {batch}")
        worst = max(worst, float(np.abs(actual - upstream).max()))
    print(f"checked: opset {OPSET}, {len(graph.graph.node)} nodes, {len(operators)} operators, batches 1, 2 and 8, "
          f"largest logit difference from the upstream model {worst:.3g}")


def rename_without_replacing(source: Path, destination: Path) -> None:
    libc = ctypes.CDLL(None, use_errno=True)
    libc.renameat2.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    libc.renameat2.restype = ctypes.c_int
    at_cwd, noreplace = -100, 1
    if libc.renameat2(at_cwd, os.fsencode(source), at_cwd, os.fsencode(destination), noreplace) != 0:
        code = ctypes.get_errno()
        raise OSError(code, os.strerror(code), str(destination))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--parseq-root", required=True,
                        help=f"a checkout of {UPSTREAM_REPOSITORY} at {UPSTREAM_REVISION}")
    parser.add_argument("--checkpoint", help=f"{CHECKPOINT_NAME}; default: torch's hub cache, fetched when missing")
    parser.add_argument("--output", required=True, help="the ONNX file to write; an existing file is not replaced")
    arguments = parser.parse_args()

    import torch
    torch.set_num_threads(min(8, len(os.sched_getaffinity(0))))
    root = Path(arguments.parseq_root).expanduser().resolve(strict=True)
    output = Path(arguments.output).expanduser().absolute()
    if output.exists():
        sys.exit(f"{output}: exists")
    check_upstream(root)
    checkpoint = checkpoint_path(arguments.checkpoint)
    model = build_model(root, checkpoint)
    # Written under another name and given its own only after the checks. A file that fails them stays under
    # that other name, which nothing reads, for whoever wants to look at it.
    staged = output.with_name(output.name + ".unchecked")
    export(model, staged)
    check(model, staged)
    rename_without_replacing(staged, output)
    digest = sha256(output)
    print(f"torch {torch.__version__}")
    print(f"{output}  {output.stat().st_size} bytes  sha256 {digest}")
    print("the released file, byte for byte" if digest == RELEASED_SHA256 else
          f"NOT the released file ({RELEASED_SHA256}): this export is another asset")


if __name__ == "__main__":
    main()
