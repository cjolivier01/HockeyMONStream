# Appearance embedding qualification

The owner requested a redistributable model for appearance tracking and team
affiliation on both GPUs. Meta's Apache-2.0 DINOv2-S/14 produces the same
FP32 embedding on MIGraphX and TensorRT within the errors below. Its first
hockey trial tied the deployed model on sweater-team retrieval and identified
fewer returning players. The production tracker and team model remain on their
existing profiles. [Upstream model card](https://github.com/facebookresearch/dinov2/blob/7764ea0f912e53c92e82eb78a2a1631e92725fc8/MODEL_CARD.md)

## Export and numerical checks

Use the three snapshot files named in `scripts/export_dinov2_appearance.py`.
The script checks each digest, exports the learned CLS token followed by L2
normalization, then compares each batch from 1 through 8 against the original
PyTorch model. The new bundle contains the ONNX graph, deterministic normalized
input tensors, reference vectors, hashes, upstream license and model notice.
[Weight snapshot](https://huggingface.co/facebook/dinov2-small/tree/ed25f3a31f01632728cabb09d1542f84ab7b0056)

```sh
python scripts/export_dinov2_appearance.py --snapshot "$DINOV2_SNAPSHOT" --output "$EXPORT"
python scripts/compare_hockey_appearance.py --dataset "$MCGILL_HOCKEY" \
    --candidate "$EXPORT/embedding.onnx" --reference "$NGC_REID_ONNX"
```

Python 3.12, torch 2.7.1+cpu, transformers 4.53.3, safetensors 0.8.0,
onnx 1.18.0, NumPy 2.5.5, Pillow 13.0.0 and onnxruntime 1.22.1 produced
ONNX opset 17 SHA-256 `fa05e810ed7e6bf73719e38bcf62899c6b44c8eeab97dd6a75e754de27c07e1c`
in two independent exports. Input `images` is FP32 NCHW with three RGB
channels and fixed 224×224 crops. Output `embedding` is FP32 with 384
components per image. CPU ONNX Runtime's largest absolute difference from
PyTorch was 3.62e-7.

On the AMD host use Python with the private MIGraphX package. On the NVIDIA
host provide the `trtexec` binary from the installed TensorRT release. Copy
the AMD result directory to the NVIDIA host to check each result directly.
Use a local temporary directory with room for a TensorRT plan.

```sh
python scripts/check_appearance_backend.py --backend migraphx --bundle "$EXPORT" --output "$AMD_RESULTS"
python scripts/check_appearance_backend.py --backend tensorrt --trtexec "$TRTEXEC" \
    --bundle "$EXPORT" --output "$NVIDIA_RESULTS" --compare-with "$AMD_RESULTS"
```

On ripper, HStream's private MIGraphX 2.12.0 compiled exact batch sizes on
ROCm 6.4.1. Meshy used a TensorRT 10.16.1.11 FP32 profile with minimum 1,
optimum 4, maximum 8 and TF32 disabled. Each ran all sizes 1–8, plus 3, 5
and 7 active inputs with zero-filled padding to 8. The largest component
errors relative to PyTorch were 6.06e-7 on AMD and 7.23e-7 on NVIDIA.
Between the GPUs the worst error was 7.68e-7 and the minimum cosine was
0.999999999993.

| Device-resident model median | 1 crop | 3 crops | 4 crops | 5 crops | 7 crops | 8 crops |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| RX 9060 XT, MIGraphX | 3.60 ms | 6.16 ms | 7.60 ms | 8.61 ms | 11.47 ms | 13.60 ms |
| RTX 5090, TensorRT | 1.05 ms | 1.38 ms | 1.64 ms | 2.08 ms | 2.75 ms | 3.08 ms |

AMD measured 25 synchronized device-resident invocations from Python.
NVIDIA used `trtexec` GPU compute timings with transfers disabled. Both
measure the standalone graph. Streaming crop extraction, tracking, full
frame latency, Jetson throughput and FP16 remain to be qualified.

## Hockey retrieval

The McGill Hockey Player Tracking Dataset provides independent CVAT labels
for player tracks, sweater color and jersey number. The probe uses two games
from the test split at revision `b7c5dff1ac05825b3934e4e376b80aac167df5f3`.
Supply the original XML and the extracted, one-indexed JPEG frames. The tool
hashes each selected image, box and identity and reports their combined
digest. It reads all images locally. [McGill dataset](https://github.com/grant81/hockeyTrackingDataset/tree/b7c5dff1ac05825b3934e4e376b80aac167df5f3)

Each tracklet contributes its middle unoccluded player box. The query is
compared by cosine to tracklets that ended at least one second before that
track began, within the same game. Team retrieval compares chest crops and
requires both squads in the earlier gallery. Player retrieval compares full
boxes among members of the same squad and requires a known matching jersey
and at least one different numbered teammate in the gallery. Officials and
goalkeepers are outside this probe. DINO uses the snapshot's bicubic resize,
center crop and ImageNet normalization. The reference uses the deployed
model's unrounded half-pixel bilinear RGB input transform.

| Clip | Player tracklets | DINO team | NGC team | DINO same-team player | NGC same-team player |
| --- | ---: | ---: | ---: | ---: | ---: |
| Pittsburgh–Washington 001 | 53 | 37/41 | 38/41 | 2/15 | 3/15 |
| Carolina–Boston 001 | 97 | 80/87 | 79/87 | 3/34 | 4/34 |
| Total | 150 | 117/128 | 117/128 | 5/49 | 7/49 |

MIGraphX, TensorRT and CPU ONNX Runtime each produced the DINO counts in
both rows from the real crops. To run the GPU probe on either host, use
`compare_hockey_appearance.py --dataset "$MCGILL_HOCKEY" --candidate "$EXPORT/embedding.onnx"`
with `--candidate-backend migraphx` or with `--candidate-backend tensorrt
--trtexec "$TRTEXEC"`.

The combined fixture digests are
`c17da4105823181da50487d9bff3b6103be9cbe2f024f8cf9d7858ef2cc29cf4`
for Pittsburgh–Washington and
`f5947280e71c25412bc90a00d416e83e46172c84f932be92183cb51b9e64f408`
for Carolina–Boston. Both models used the same fixed crops and eligible
queries. This probe supplies team labels to the gallery. Production
`TeamClusterer` fits centroids without labels, and NvDCF combines motion
and multiple observations to carry a player through gaps. Those end-to-end
metrics, confidence and coverage on further games remain open.
