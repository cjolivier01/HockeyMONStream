# DINOv2 ViT-S/14 appearance qualification

Meta released the DINOv2-S/14 backbone under Apache License 2.0. The export
uses the 384-dimensional CLS output, freezes the positional embeddings on a
224-by-224 crop, and adds L2 normalization. It uses the original learned
weights. The snapshot does not include a hockey identification head.
[Upstream model card](https://github.com/facebookresearch/dinov2/blob/7764ea0f912e53c92e82eb78a2a1631e92725fc8/MODEL_CARD.md)
and [published weights](https://huggingface.co/facebook/dinov2-small/tree/ed25f3a31f01632728cabb09d1542f84ab7b0056).

The exported bundle carries this notice and the upstream Apache license.
The player-model catalog continues to use its qualified NVIDIA contracts.
