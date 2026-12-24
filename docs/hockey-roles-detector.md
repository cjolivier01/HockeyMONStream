# Hockey roles detector

**Hockey roles — mixed refs 2x iter 412500 (YOLOv8-m, 1984x736)** is the default
detector. **Hockey roles — distilled refs 2x iter 637500 (YOLOv8-s, 1984x736)**
is a lower-cost three-class alternative. The default role model uses the
original-background checkpoint at iteration 412500, trained with CrowdHuman,
hockey images with restored backgrounds, spectator person labels, and camera
degradation augmentation. Its classes are `0: person`, `1: goalie`, `2: official`.
Official-containing hockey frames are repeated twice during training. CrowdHuman
mAP is 0.528, original-background hockey mAP is 0.622, and official AP is 0.589.
The preceding original-background model had CrowdHuman mAP 0.527, hockey mAP
0.623, and official AP 0.585; the previous gray-background roles model had
CrowdHuman mAP 0.530 and the person-only epoch-90 model 0.534. The old gray
hockey validation score used different imagery/annotations and is not directly
comparable.

On a 24-frame offline check of rendered Littleton Hawks and CAHA Golden Bears
program video, this checkpoint produced 25 raw REF predictions in 16 frames,
versus 21 in 15 frames for the prior original-background model at the same
0.25 threshold. Crowded netted scenes remain ambiguous and some clear referees
are still labeled as person, so these counts do not establish recall, precision,
or tracking stability.

The checkpoint, dynamic-batch ONNX, labels, and provenance are published at
https://github.com/cjolivier01/HockeyMONStream/releases/tag/pretrained-assets-v1 .
Each roles model has four precision variants which pin its own ONNX and the shared
label SHA-256. FP32/FP16 run directly; BF16/INT8 use the existing preparation
workflow. Both ONNX models take RGB/255 at 1984×736 and return decoded xyxy,
confidence, and class index; batch sizes 1 and 2 are validated.
The distilled S option is native-HStream-only until HockeyMON receives its
matching detector profile.
The replacement assets have `hockey_roles_original_refs2x` and their content hashes in
their filenames. Updated applications download these automatically when the
selected roles option is selected. Old assets remain available for older versions;
new engine and INT8 calibration paths prevent reuse of the gray model's caches.
BF16/INT8 must be prepared again for the new weights. Explicit custom model/engine
overrides retain their selected files. HockeyMON's `hockey-roles` profile pins the
matching PyTorch checkpoint.

Under Program tracking, **Ignore referees for play tracking** and **Ignore goalies
for play tracking** independently exclude those roles from camera subjects. Both
start off. The canonical settings are `rink.tracking.cam_ignore_referees` and
`rink.tracking.cam_ignore_goalies`; native camera YAML uses `ignore-referees` and
`ignore-goalies`. Detections, object tracking, and telemetry remain intact. Tracked
boxes show GOALIE or REF, with no person/player word. A single-class detector cannot
recognize these roles, so its tracks are unaffected by the switches.

NVIDIA uses the detector's semantic labels; AMD uses the model's declared
`person-roles` class indices. Arbitrary nonzero COCO classes are not treated as
hockey roles. NVIDIA and HockeyMON accept live role-filter changes through their
existing frame-owner controls; AMD retains its existing limitation on live camera
tuning and consumes the settings at launch. No video readback is added.

A checkpoint's validation score does not establish accuracy on every rink.
Review the role labels on the actual game before relying on role-based framing.

Largest-person selection ranks everyone before these camera-only role exclusions.
An excluded referee or goalie in the largest N consumes that slot; a smaller
excluded person does not. See [player size filtering](player-size-filtering.md)
for ties, sparse frames and the separate percentage filter.
