#!/usr/bin/env python3
"""Export the pinned DINOv2-S/14 appearance candidate for offline qualification."""

import argparse
import json
import os
import shutil
from pathlib import Path

# ONNX Runtime's package sends what a process runs to Microsoft unless this is set before it is imported
# (docs/user-storage.md).
os.environ["ORT_DISABLE_TELEMETRY"] = "1"

from prepare_player_models import digest, publication

REVISION = "ed25f3a31f01632728cabb09d1542f84ab7b0056"
FILES = {
    "config.json": "1809f83e3bdb1609a501a610ad4a742f4fd8ae44d72ca4aa0df52d1f2ac8628d",
    "model.safetensors": "ae1e99fcefd534ed978cdeb8326f08030c96e28b7a81ffcbc98a857c84d14be1",
    "preprocessor_config.json": "14e780d86fa1861f8751f868d7f45425b5feb55c38ca26f152ca5097ab30f828",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snapshot", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True, help="new directory for the graph and reference arrays")
    args = parser.parse_args()
    for name, expected in FILES.items():
        if digest(args.snapshot / name) != expected:
            parser.error(f"{name} differs from facebook/dinov2-small at {REVISION}")

    import numpy as np
    import onnx
    import onnxruntime as ort
    import torch
    import transformers
    from safetensors.torch import load_file
    from transformers import Dinov2Config, Dinov2Model

    torch.set_num_threads(4)
    config = Dinov2Config.from_json_file(args.snapshot / "config.json")
    config._attn_implementation = "eager"
    model = Dinov2Model(config).eval()
    model.load_state_dict(load_file(args.snapshot / "model.safetensors"), strict=True)

    class FixedCropEmbedding(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.patches = model.embeddings.patch_embeddings
            self.cls = model.embeddings.cls_token
            self.encoder = model.encoder
            self.norm = model.layernorm
            # The crop has a fixed 16 x 16 patch grid. Export these interpolated
            # weights once so each runtime sees the same positional embedding.
            tokens = torch.empty(1, 257, config.hidden_size)
            self.register_buffer("positions", model.embeddings.interpolate_pos_encoding(tokens, 224, 224).detach())

        def forward(self, images):
            patches = self.patches(images)
            cls = self.cls.expand(images.shape[0], -1, -1)
            tokens = torch.cat((cls, patches), dim=1) + self.positions
            features = self.encoder(tokens, return_dict=False)[0]
            return torch.nn.functional.normalize(self.norm(features[:, 0]), dim=1)

    with publication(args.output) as stage, torch.inference_mode():
        notices = Path(__file__).resolve().parents[1] / "configs/player-models"
        shutil.copyfile(notices / "licenses/dinov2-LICENSE.txt", stage / "LICENSE")
        shutil.copyfile(notices / "notices/dinov2-appearance.md", stage / "NOTICE.md")
        graph = stage / "embedding.onnx"
        rng = np.random.default_rng(20261202)
        processor = json.loads((args.snapshot / "preprocessor_config.json").read_text())
        rgb = rng.integers(0, 256, (8, 3, 224, 224), dtype=np.uint8)
        mean = np.asarray(processor["image_mean"], dtype=np.float32).reshape(3, 1, 1)
        std = np.asarray(processor["image_std"], dtype=np.float32).reshape(3, 1, 1)
        images = torch.from_numpy((rgb.astype(np.float32) / 255.0 - mean) / std)
        wrapper = FixedCropEmbedding().eval()
        torch.onnx.export(
            wrapper,
            images[:1],
            str(graph),
            opset_version=17,
            dynamo=False,
            input_names=["images"],
            output_names=["embedding"],
            dynamic_axes={"images": {0: "batch"}, "embedding": {0: "batch"}},
        )
        onnx.checker.check_model(str(graph))
        options = ort.SessionOptions()
        options.intra_op_num_threads = 4
        session = ort.InferenceSession(str(graph), options, providers=["CPUExecutionProvider"])
        errors = {}
        for batch in range(1, 9):
            source = images[:batch]
            reference = torch.nn.functional.normalize(model(source).pooler_output, dim=1).numpy()
            (result,) = session.run(["embedding"], {"images": source.numpy()})
            if result.shape != (batch, 384) or not np.isfinite(result).all() or not np.isfinite(reference).all():
                raise ValueError(f"Invalid embedding for batch {batch}")
            np.testing.assert_allclose(result, reference, rtol=1e-4, atol=2e-5)
            errors[batch] = float(np.max(np.abs(result - reference)))
        np.save(stage / "images.npy", images.numpy())
        np.save(stage / "embedding.npy", reference)
        record = {
            "source": f"https://huggingface.co/facebook/dinov2-small/tree/{REVISION}",
            "source_sha256": FILES,
            "torch": torch.__version__,
            "transformers": transformers.__version__,
            "onnx": onnx.__version__,
            "onnxruntime": ort.__version__,
            "opset": 17,
            "cpu_max_absolute_error_by_batch": errors,
            "sha256": {name: digest(stage / name) for name in ("embedding.onnx", "images.npy", "embedding.npy")},
        }
        (stage / "qualification.json").write_text(json.dumps(record, indent=2) + "\n")
        print(json.dumps(record, indent=2))


if __name__ == "__main__":
    main()
