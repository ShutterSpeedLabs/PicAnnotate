<img src="../resources/brand/picannotate.svg" width="48" alt="PicAnnotate logo">

# PicAnnotate — Code Review & Feature Roadmap (2026-12-17)

Scope: full review of `picannotate.*`, `ui/`, `core/`, `io/`, `ai/`, `trackers/` (~22k lines, branch `dev_windows` @ 6641baf),
plus a survey of open-source and commercial annotation tools and of locally-runnable AI models.

Each item has an ID and a recommendation: **DO** (next phase), **LATER** (worth doing, lower priority), **SKIP/OPTIONAL**.
Effort: **S** = days, **M** = 1–3 weeks, **L** = > 1 month.

---

## 0. Where the app stands

Strong foundation — already ahead of LabelImg/LabelMe in several areas:
rect (rotatable) / polygon / polyline / keypoint / skeleton shapes with keypoint templates; label classes with
allowed-geometry rules; QUndoStack with macro grouping; atomic `QSaveFile` saves; autosave + recovery; image folders and
video; tracks with keyframes, interpolation, outside/occluded flags and a NanoTrack tracker; YOLOv8/11 det+seg
pre-annotation with a non-destructive prediction review layer; SAM v1 (MobileSAM / ViT-B) click/box segmentation;
CLIP zero-shot relabelling; model manager with SHA-256 verified downloads; COCO + YOLO (detect/obb/seg/pose) import/export;
dataset builder with blur/duplicate filtering.

Main gaps: **data-integrity bugs in the project file**, **canvas ergonomics** (zoom/pan/shortcuts/vertex editing),
**no frame cache**, and versus the market: **text-prompted "find all"**, **detector→tracker video automation**,
**attributes/tags**, **review/QA**, **more formats**, **dataset curation**.

---

## 1. Bugs & correctness (by severity)

### P0 — can silently corrupt or lose annotations

| ID | Issue | Where | Fix | Effort | Rec |
|---|---|---|---|---|---|
| B1 | Folder annotations are saved by **frame index**, not file name. Adding/removing/renaming one image shifts every later annotation onto the wrong image. Imported COCO datasets (saved as type `folder`, reopened with name sort) reopen with annotations on the **wrong images**. | `core/project.cpp:452-458`, `:521`, `:49-60` | Project format v4: store file name (relative path) per frame, match by name on load, migrate v3. | M | **DONE** |
| B2 | Absolute source paths only; if the folder/video moved, the project cannot be opened at all. | `core/project.cpp:531` | Relative-to-project paths + "Locate source…" relink dialog. Validate video frameCount on load. | S | **DONE** |
| B3 | Frames with zero shapes are not saved, so "reviewed / intentionally empty" is lost; export with *include empty frames* treats never-visited frames as confirmed background. | `core/project.cpp:456`, `io/frameexporter.cpp:55` | Persist review status for empty frames; export only frames marked done/empty. | S | **DONE** |
| B4 | EXIF orientation ignored (`QImage(path)` without `setAutoTransform`). Phone photos annotated sideways → misaligned labels in Ultralytics/cv2 training. | `core/imagefoldersource.cpp:88,109`, `io/yoloformat.cpp:695` | `QImageReader::setAutoTransform(true)` everywhere sizes/pixels are read. *Correction (Phase 1): Qt 6 already applies EXIF orientation in `QImage(path)` and `QImageReader::size()`, so labels were not sideways in the app. `cv::imread` applies it by default too. The real gap was that OpenCV could not open non-ASCII paths at all (B7). Every image read now goes through `core/fileio`, so all paths agree on orientation and open any file name.* | S | **DONE** |
| B5 | Dataset import is not undoable and leaves the project "clean" → closing the app doesn't prompt to save imported work. | `io/datasetimporter.cpp:148`, `picannotate.cpp:760-770` | Mark project dirty (recoveredUnsaved-style flag) after import; optional backup before replace. | S | **DONE** |
| B6 | Deleting a box on an **interpolated** track frame truncates all later keyframes. | `core/annotationcontroller.cpp:151-154` | Offer "hide from here (outside)" vs "delete track from here"; default non-destructive. | S | **DONE** |
| B7 | Non-ASCII Windows paths: `cv::imwrite(path.toStdString())` fails on every frame; `VideoCapture` unreliable. | `io/datasetbuilder.cpp:355`, `core/videoframesource.cpp:7` | Write via `cv::imencode` + `QFile`; open video with UTF-8-safe path / short path. | S | **DONE** |

### P1 — wrong results / broken features

| ID | Issue | Where | Fix | Effort | Rec |
|---|---|---|---|---|---|
| B8 | **Ctrl+E is bound to both Edit Label and Export Dataset** → ambiguous shortcut; neither fires. | `picannotate.ui:377,537` | Export → Ctrl+Shift+E; Edit label → E / F2. | S | **DONE** |
| B9 | SAM embedding cache keyed by frame index only → after opening a new source on frame 0, clicks decode against the **previous image**. | `ai/samcontroller.cpp:140` | Key by (source generation, frame index); invalidate in `onSourceOpened`. | S | **DONE** |
| B10 | SAM encode requests pile up while scrubbing or tracking (≈2 encodes per frame passed, never cancelled) → SAM busy for minutes. | `ai/samcontroller.cpp:141-181` | One encode in flight + "latest wins" coalescing; pause SAM during tracking. | S | **DONE** |
| B11 | CLIP applies results by shape index; editing that frame mid-run relabels the wrong shapes. | `ai/clipcontroller.cpp:257-298` | Apply by shape UUID; check requestId. | S | **DONE** |
| B12 | Batch YOLO run keeps going on a **new** source after Open. | `picannotate.cpp:763,851` | Cancel runs + disable Open while a run is active. | S | **DONE** |
| B13 | Changing model or execution provider has no effect until restart; CPU fallback is silent; worker threads read `ModelManager` hash while GUI mutates it. | `ai/modelmanager.cpp`, `ai/onnxsession.cpp:56`, `ai/modelregistry.cpp:107-117` | Hook `selectionChanged`/`preferredProviderChanged` → release+reload; show active provider; pass immutable spec copies to workers. | S | **DONE** |
| B14 | YOLO: seg-mask crop misaligned on high-res frames; NMS-free heads (YOLOv10/YOLO26 `[1,300,6]`) decode as garbage; fine-tuned models silently get COCO names truncated. | `ai/yolodetector.cpp:364-393,125,159` | Upsample to content area then crop; detect end-to-end layout; read `names` from ONNX metadata. | M | **DONE** |
| B15 | YOLO export: `a.jpg`+`a.png` overwrite the same `a.txt`; stale label files survive re-export; class names unquoted in `data.yaml` (`no`, `on`, `#`…); no `flip_idx` for pose; clamped keypoints keep visibility 2. | `io/yoloformat.cpp:493,556,465` | Unique stems, clean output dir (with confirm), YAML quoting, flip_idx from template symmetry. | S | **DONE** |
| B16 | COCO: polygons truncated to first ring; RLE/`iscrowd` dropped on import; JSON width/height trusted over real image; same-basename merge; shape ids not round-tripped (re-import duplicates). | `io/cocoformat.cpp:633,663`, `core/project.cpp:226` | Multi-ring polygons, RLE decode/encode, verify sizes, keep ids in `attributes`. | M | **DONE** |
| B17 | Video seeking with `CAP_PROP_POS_FRAMES` is inaccurate on VFR/long-GOP files → frame N while scrubbing ≠ frame N exported. | `core/videoframesource.cpp:44`, `io/frameexporter.cpp:38` | Seek to prior keyframe + decode forward by PTS; build a frame index on open. | M | **DONE** |
| B18 | Train/val split: any val fraction > 0.33 becomes 50%; adjacent near-identical video frames leak across splits; no test split. | `io/frameexporter.cpp:74` | Exact ratio, seeded shuffle, group-by-sequence chunks, train/val/test. | S | **DONE** |
| B19 | Tracker: re-find does not re-init NanoTrack; template replaced every frame (drift); a 0.3–0.5 score box is written before stopping; boxes not clamped. | `trackers/objecttracker.cpp:76-85`, `trackers/trackcontroller.cpp:136-146` | Fix re-init, fixed + slow-update template, clamp, threshold before write. | S | **DONE** |
| B20 | Dataset builder: `bool m_cancelled` data race + `QThread::terminate()`; same-stem videos from different folders overwrite each other. | `io/datasetbuilder.h:118`, `ui/datasetwizard.cpp:110`, `io/datasetbuilder.cpp:349` | `std::atomic_bool`, cooperative cancel, prefix with source index. | S | **DONE** |
| B21 | Class export ids follow list order — removing/reordering a class renumbers earlier exports. | `io/cocoformat.cpp`, `io/yoloformat.cpp` | Stable per-class export index stored in schema. | S | **DONE** |
| B22 | Shipped model catalogue has **no URLs or hashes** → "Download" can't work out of the box. | `resources/ai/models.json` | Fill URLs + SHA-256 for permissively-licensed models (see §5 licensing). | S | **DONE** |

### P2 — minor
Rotation interpolation goes the long way across 0° (`core/tracktimeline.cpp:30`); tracker output saved as `Manual` (`:135`);
occluded flag never exported; SAM low-res mask path thresholds before upsampling (`ai/samsegmenter.cpp:337`);
`has_mask_input` name-match order dependence (`:101`); CLIP crops stretched at image borders (`ai/clipclassifier.cpp:360`);
CLIP confidence gate meaningless with ≤ 3 classes; letterbox 0.5px offset (`ai/imageblob.cpp:55,70`); disk-write errors
reported as "Operation canceled" (`ai/modeldownload.cpp:87`); folder sort is not natural (`img10` before `img2`);
spin box is 0-based while the label says "Frame 1 / N" (`ui/framenavigator.cpp`); `VOC` header is dead code (`io/vocformat.h`).
**Rec: DO alongside related work (all S).**

---

## 2. UI / UX review

| ID | Finding | Recommendation | Effort | Rec |
|---|---|---|---|---|
| U1 | No mouse-wheel zoom, zoom isn't anchored at the cursor, no panning (wheel just scrolls). | Ctrl/plain-wheel zoom at cursor, Space+drag / middle-drag pan, zoom % in status bar, 1:1 shortcut. | S | **DONE** |
| U2 | No shortcuts for draw tools, next/prev frame, zoom or fit (only S for SAM). | Defaults: `R` box, `P` polygon, `L` polyline, `K` point, `O` skeleton, `S` SAM, `V`/Esc select, `A`/`D` prev/next, `Ctrl+wheel`, `F` fit, `1–9` pick class, `Ctrl+D` duplicate, `Del`. Add a shortcut editor in Preferences. | S | **DONE** |
| U3 | No icons at all — `.ui` uses freedesktop theme names (`zoom-in`, `go-next`) that don't exist on Windows; tool buttons are text-only. | Bundle an SVG icon set (e.g. Lucide/Material Symbols — permissive) in `resources.qrc`, light/dark aware. | S | **DONE** |
| U4 | Polygons/polylines can't be moved as a whole, vertices can't be inserted or deleted; while drawing, no Backspace-to-undo-point and no click-first-point-to-close. | Drag body to move; double-click/`Alt+click` edge inserts vertex; `Shift+click`/`Del` on vertex removes; close on first point; Backspace removes last point. | S | **DONE** |
| U5 | Shapes can be drawn/dragged outside the image. | Clamp to image rect (setting). | S | **DONE** |
| U6 | Relabelling is a modal `QInputDialog`; new shapes always take the panel's current class. | Number keys assign class to selection; optional LabelMe-style quick popup with type-to-filter after drawing; recent classes first. | S | **DONE** |
| U7 | Every edit rebuilds the whole scene (`setShapes` deletes all items) → selection lost after each edit, slow with hundreds of shapes. | Incremental item updates keyed by shape id; keep selection across edits. | M | **DONE** |
| U8 | Single selection only; no copy/paste, duplicate, or "copy annotations from previous frame". | Rubber-band multi-select, batch relabel/delete, Ctrl+C/V across frames, "Repeat previous frame" (Roboflow). | M | **DONE** |
| U9 | Frame list is a plain file-name list. | Status icons (none / in-progress / done / empty / has predictions), shape count, filter by status/class/name, natural sort; optional thumbnail grid view. | M | **DONE** (grid: LATER) |
| U10 | "Annotations on this frame" is a plain string list. | Table: colour swatch, class, type, source (manual/AI/tracked), confidence, eye (hide), lock; hide-by-class; hover links list ↔ canvas. | M | **DONE** |
| U11 | Frame slider decodes synchronously on every value while dragging (laggy scrub); no timeline markers; no speed control. | Throttled scrub (decode latest only), keyframe/annotated-frame ticks on the timeline, playback speed, jump to next unannotated / next keyframe. | M | **DONE** |
| U12 | No crosshair guide, brightness/contrast/gamma, fill opacity, or colour-by-instance. | Add to View menu + small overlay toolbar. | S | **DONE** |
| U13 | Status bar shows only transient messages. | Permanent: cursor x,y (image px), pixel value, zoom %, image size, shape count, active model/provider. | S | **DONE** |
| U14 | `picannotate.cpp` is a 1,963-line god class wiring every controller. | Split incrementally: `ToolController` (draw modes/shortcuts), `FrameSession` (navigation + caching), `AiCoordinator` (SAM/CLIP/YOLO/tracking run-locking). Do as part of the touched features, not as a big-bang rewrite. | M | **DO (incremental)** |
| U15 | First-run experience: empty canvas, no hint. | Welcome panel with Open Folder / Open Video / Recent projects. | S | LATER |

---

## 3. Performance

| ID | Issue | Fix | Effort | Rec |
|---|---|---|---|---|
| P1 | Every frame decoded on the GUI thread, no cache, no prefetch (folders and video); tracker decodes each frame twice. | Background decoder thread + LRU frame cache (N frames / MB budget) + prefetch next/prev; share decoded frame with tracker/SAM. | M | **DONE** |
| P2 | `labelUsage`/`removeLabelClass` touch every frame (reads 50k image headers on a 50k folder); `coveredFrames`/`totalShapeCount` build millions of shapes on Export click; `shapeTargetAt` + `resolvedShapes` recomputed per edit. | Iterate only stored frames; compute track coverage from keyframe intervals; cache resolved shapes per frame with invalidation. | S | **DONE** |
| P3 | Save/autosave serialise indented JSON on the GUI thread. | Compact JSON, serialise snapshot on worker thread. | S | **DONE** |
| P4 | YOLO always runs on CPU via `cv::dnn` (DNN_TARGET_CPU), column-strided decode loop, no top-k. | Run YOLO through ORT (gets DirectML/CUDA), transpose once, top-k before NMS. | M | **DONE** |
| P5 | Batch pipeline fully serial (decode → infer → post). | Pipeline decode of frame N+1 during inference of N. | S | **DONE** 2026-12-23 |
| P6 | SAM: ~5 full-image copies in preprocessing, 4 MB embedding copied per click, single-frame embedding cache, no IO binding. | Reduce copies, LRU of last K embeddings, IO binding for DirectML. | M | LATER |
| P7 | CLIP: 4×N text runs and one run per region at batch 1. | Batch text prompts and crops. | S | LATER |
| P8 | ORT: no intra-op thread cap (oversubscription with OpenCV/Qt pools), no optimised-model cache, no FP16/INT8 tensors, no run cancellation. | Thread caps, `SetOptimizedModelFilePath`, float16 support, `RunOptions::SetTerminate`. | M | LATER |
| P9 | Export runs synchronously, no progress/cancel. | Worker + progress dialog. | S | **DONE** |

---

## 4. New features — what the market has and what to adopt

Survey covered CVAT, Label Studio, X-AnyLabeling, LabelMe, VIA, makesense.ai, FiftyOne, Autodistill, Roboflow, V7 Darwin,
Encord, Labelbox, SuperAnnotate, Supervisely, Kili, Dataloop, Segments.ai, T-Rex Label, Ultralytics Platform.
Market direction in 2026: **SAM 3 concept prompts ("find all <text>" / "find all like this box")**, **SAM 2 video propagation**,
**model-in-the-loop accept/reject**, **QA rules & consensus**, **embedding-based curation**.

### Tier 1 — recommended next

| ID | Feature | Seen in | Effort | Rec |
|---|---|---|---|---|
| F1 | **Text-prompt "Find all"**: type "forklift, pallet" → open-vocab detector (Grounding DINO-T, Apache-2.0) → optional SAM box-refine to polygons → lands in the existing Predictions review panel with per-class thresholds. | Roboflow, CVAT, LabelMe, V7, Encord, X-AnyLabeling | M | **DONE** 2026-12-23 |
| F2 | **Box → mask/polygon refinement**: SAM with box prompt on selected/all boxes; multi-mask choice; iterative refine via `mask_input`; keep holes/multi-part. | CVAT, Roboflow | S–M | **DONE** 2026-12-23 |
| F3 | **SAM upgrade**: SAM 2.1 (tiny/small, Apache-2.0) + EfficientSAM for images; read encoder size from the model. | everyone | M | **DONE** 2026-12-23 (SAM 2.1) |
| F4 | **Detector + ByteTrack auto-tracks**: run a detector over a frame range and link into tracks with sparse keyframes + interpolation; tracker runs backward too. | X-AnyLabeling, Supervisely, CVAT | M | **DONE** 2026-12-23 |
| F5 | **Attributes & tags**: per-class attribute schema (enum/bool/number/text) edited in a side panel; per-track and per-frame attributes; image-level tags/classification. Data model already has a `QVariantMap`. | CVAT, Label Studio, X-AnyLabeling | M | **DONE** 2026-12-23 |
| F6 | **Review / QA mode**: use the existing (unused) `ReviewStatus` — mark frame done/needs-fix/skip, filter by status, "next unreviewed"; validation rules (min box size, required attributes, keypoint count, no unlabeled shapes) as warnings before export. | Encord, CVAT, Roboflow | M | **DONE** 2026-12-23 |
| F7 | **Formats**: Pascal VOC (stub exists), LabelMe JSON, CVAT XML (images + video tracks), MOT, semantic-mask PNG, DOTA / YOLO-OBB import, COCO RLE; merge-import with label remapping. | most tools | S each | **DONE** 2026-12-23 ([Datasets](DATASETS.md)) |
| F8 | **Dataset stats & health check**: per-class counts, box-size histogram, empty/unvisited frames, tiny/duplicate/out-of-bounds boxes, class imbalance, per-split counts. | CVAT, Roboflow | S | **DONE** (Check Dataset) |

### Tier 2 — high value, after Tier 1

| ID | Feature | Seen in | Effort | Rec |
|---|---|---|---|---|
| F9 | **Embedding curation**: CLIP image tower (already loaded) or DINOv2 → similarity search ("find images like this"), near-duplicate removal, "most unique first" ordering for annotation priority. | FiftyOne, Encord, Labelbox | M | **DONE** 2026-12-23 ([how](FINDING_AND_REVIEW.md#similar-images)); near-duplicates are in the dataset check |
| F10 | **Exemplar "find similar"**: draw one box, find all look-alikes (SAM 3 exemplars, or YOLOE visual prompt — AGPL). | T-Rex Label, Roboflow, Encord | M | LATER |
| F11 | **SAM 2.1 video propagation**: mask/polygon tracked forward/backward with memory, re-prompt on drift. | CVAT, Label Studio, Supervisely | L | **DONE** 2026-12-23, also with EdgeTAM and SAM 3 ([how](FINDING_AND_REVIEW.md#follow-with-sam)) |
| F12 | **Raster mask layer**: brush/eraser/magic-wand, polygon union/subtract/simplify, ellipse/circle shape. | CVAT, X-AnyLabeling | M | **DONE** 2026-12-23; what is painted is kept as polygons, by decision ([how](FINDING_AND_REVIEW.md#brush-eraser-and-magic-wand)) |
| F13 | **Model zoo**: RF-DETR / D-FINE (Apache-2.0), YOLO26 NMS-free, YOLO pose/OBB/classify heads, tiled (SAHI) inference for small objects, "bring your own ONNX" YAML config. | X-AnyLabeling | M | LATER (D-FINE: done) |
| F14 | **Model-vs-label disagreement view** (FP/FN/low-IoU "mistakenness" list) to find label errors. | FiftyOne, Encord | M | **DONE** 2026-12-23 ([how](FINDING_AND_REVIEW.md#label-mistakes)) |
| F15 | **Persist predictions** in the project so a long batch run survives a restart. | Encord, Roboflow | S | **DONE** 2026-12-23 ([how](FINDING_AND_REVIEW.md#predictions-stay)) |

### Tier 3 — optional / niche

| ID | Feature | Rec |
|---|---|---|
| F16 | SAM 3 / 3.1 text-concept segmentation (best quality, but ~heavy on CPU and custom Meta licence — offer as optional download). | **DONE** 2026-12-23 for finding by text, clicks and videos, as an optional download |
| F17 | Florence-2 (MIT): captions, OCR, region proposals; PP-OCR for text annotation. | OPTIONAL |
| F18 | Temporal events / frame-range classification for video. | OPTIONAL |
| F19 | Two-annotator comparison: IoU matching, agreement score, confusion matrix. | OPTIONAL |
| F20 | Label snapshots/versions per export; CLI batch mode (`picannotate --export ...`). | OPTIONAL |
| F21 | Cuboids, point clouds, audio. | SKIP |
| F22 | Datasets for vision-language models: decided on 2026-12-22, built in stages (section 8). | DO |

---

## 5. Licensing notes (important if PicAnnotate may be sold)

- **Do not copy code** from X-AnyLabeling, LabelMe, makesense.ai (GPL-3.0) — ideas only.
- Bundle-safe models (Apache-2.0 / MIT): SAM 2.1, MobileSAM, EfficientSAM, Grounding DINO-T, RT-DETR/D-FINE, RF-DETR (N/S/M/L det + seg), Florence-2, DINOv2, ByteTrack/BoT-SORT.
- **AGPL-3.0** (Ultralytics YOLOv8/11/26, YOLOE) and **GPL-3.0** (YOLO-World): fine as *user-downloaded* weights the app merely runs; don't bundle them in a closed-source installer without an Ultralytics enterprise licence.
- **Non-commercial**: EdgeSAM (S-Lab), CoTracker3 (CC-BY-NC) — avoid.
- **Custom Meta licences**: SAM 3/3.1, DINOv3 — commercial use permitted with restrictions; ship as optional downloads with the licence text.

---

## 6. Decisions (2026-12-17)

- **Licensing:** non-commercial, may be open-sourced. Licence choice is left open: all code is original (no GPL code copied), and every model was a separate download. Changed since: light models are built in ([which, and their licences](THIRD_PARTY.md)); heavy ones are fetched by the Model Manager.
- **Hardware:** laptops and workstations equally, on Windows, Linux and Mac, with any maker's graphics card or none ([how](GRAPHICS_CARDS.md)). Light models are the defaults; heavy ones (SAM 3, SAM 2.1-large) are optional, picked by the detected hardware.
- **Workloads:** detection, segmentation, keypoints/pose and video tracking all matter.
- **Scope:** all four phases, in order.
- **Project file:** v3 files open as before and save as v4, with a one-time `.v3.bak` backup.
- **Phase 4 AI:** F1 Find All (text), F2+F3 SAM 2.1 / EfficientSAM with box→mask, F4 ByteTrack auto-tracks, F16 SAM 3 as an optional download.
- **Git:** one branch per phase off `dev_windows`, one commit per item ID, merged when the phase builds clean. Nothing is pushed unless asked.
- Items not covered above follow the **DO / LATER** recommendations in this document.

## 7. Suggested phasing

1. **Phase 1 — Data safety & correctness** (≈1–2 weeks): B1–B22, P2.
2. **Phase 2 — Annotation ergonomics** (≈2–3 weeks): U1–U13, P1, P3, P9, U14 incrementally.
3. **Phase 3 — Formats & QA** (≈2–3 weeks): F5–F8.
4. **Phase 4 — AI assistance** (≈3–5 weeks): F1–F4, P4–P5, B14 depth.
5. **Phase 5 — Curation & advanced** : Tier 2 by demand.

## 8. Datasets for vision-language models (2026-12-22)

The app exported for PaliGemma and Gemma 4 at first. A review of that export, with research on what these models need, gave this order:

1. **Corrections (done):** lists of objects and "nothing here" only from images marked *boxes complete*; no segmentation or keypoint sample where part of a class lacks them; words in reading order; one object for shapes that are its parts; no duplicate or contradicting prompts; Google's outline format; a split that is grouped by video and kept by the project; who wrote each text, and whether it was reviewed; training scripts that train on whole answers and score each task properly.
2. **Samples made from existing boxes (done):** presence, counting, lists, places, left and right, phrases such as "the car on the left", region captions, outlines by phrase, and "nothing here" for outlines, with balanced answers; names for training and several wordings per question, in English and Hindi; and a **dataset check** before export. See [Training data](TRAINING_DATA.md).
3. **More models (done):** Qwen3-VL and newer, InternVL, Florence-2, each with a training script that was run on a miniature or the smallest real model; files for LLaMA-Factory and ms-swift; the dataset check for every model.
4. **Local AI help (done):** drafts of captions, questions, phrases and image text by a model on the user's own server, kept as drafts until accepted; a built-in text reader for Hindi and English. See [Drafts](DRAFTS.md).
5. **Small objects and results (done):** parts of images where objects are too small, every Nth frame, the trained model's answers compared with the labels, and a Train window with progress, stop and continue.
6. **Video and chats (done):** questions about clips, timed events, several images, longer chats, for Qwen, Gemma 4 and InternVL.

The workstation with an RTX 5090 runs Ubuntu: [Setup](WORKSTATION_UBUNTU.md). The Linux and CUDA parts were written on a laptop without either: every file was compiled for Linux as a check, and the first run waits for the workstation. Not tried yet: training the large models, and LLaMA-Factory and ms-swift with clips.

## 9. Quality, training and labelling (2026-12-24)

After a comparison with FiftyOne, Datumaro, Label Studio, CVAT and Roboflow, these were decided and are built in this order. Left out by decision: 3D boxes, cloud storage, teamwork, other kinds of data, automation.

1. **Quality, statistics and search (done):** [Quality](QUALITY.md), also with vision-language models of one's own in two steps.
2. **Drawing and video tools (done):** [Drawing](DRAWING.md).
3. **Scores, comparison and look-alikes (done):** [Scores](QUALITY.md#scores-of-a-model).
4. **Training of detectors (done):** RF-DETR and classes of images, free licences only; [Training](TRAIN_DETECTOR.md).
5. **Dataset tools (done):** thirteen more formats, export with changes, merging, versions, history, public datasets; [Datasets](DATASETS.md).
6. **AI services (done):** cloud services with one's own key, switched off at first; one's own model servers; new training images by sd.cpp; [AI services](AI_SERVICES.md).
7. **Screen designer (done):** own questions, choosing the better answer, images side by side, videos; [Labelling screens](SCREENS.md).
8. **Sound (done):** labels on recordings, transcripts, speaking instead of typing; [Recordings](SOUND.md).
9. **Final tests (done):** every test on Windows, Linux and Mac, the window by hand on thermal images.

What was measured on GitHub's computers, on made-up and easy images, without a graphics card (60 to train on, 12 to check with):

| Learnt | Steps | Found | How exact |
|---|---|---|---|
| boxes | 60 | 17 of 17, in one of the runs one more that is not there | AP 93 to 97 |
| outlines | 60 | 17 of 17 | AP 91 to 93; cover 96 % of the true ones |
| turned boxes | 60 | 17 of 17, some of them with a score of only 0.1 | AP 89 to 90; cover 95 to 96 % |
| keypoints | 60 | 19 of 19 | 2 to 6 pixels off |
| classes of images | 36 (Nano), 90 (Small) | 12 of 12 | |

The scores are those of pycocotools to the sixth decimal, and the ready RF-DETR gives what the original program gives.

**Not tried yet**, as nothing here could show it: a training on an NVIDIA card with real images, the services on the internet with real keys, a real audio.cpp and a real sd.cpp server (all of these were tried against stand-ins that answer as their documentation says).

## 10. Heavy work on another computer (2026-12-24)

The window stays on one computer, and a stronger one of the user's own does the heavy work, through SSH: [how](REMOTE.md).

1. **Connection, and setting itself up there (done):** AI > Computers, a switch in the bar at the bottom.
2. **AI models there (done):** all that the program runs itself. The answers are those of the same model on that computer, to the last digit.
3. **Trainings there (done):** they go on without the window; the finished model comes back.
4. **Servers there (done):** Ollama, llama.cpp, LM Studio, speech and image servers.

5. **Folders there (done):** opening and saving on every computer in the same windows, copying, renaming and deleting; projects are kept on both computers.
6. **Checks and exports there (done):** the quality check measures images where they are, and exports copy and change them there.

7. **What is missing there (done):** one list of driver, CUDA, Python with PyTorch, Ollama and a fitting model, with ticks; for Linux, Windows and Mac, through this computer's internet where the other has none.

**Planned, not built:** a connection without SSH. Qt's encryption was tried for it and works.

**Not tried yet:** a real graphics card on the other computer, and a slow or wireless network. The tests use two programs on one computer, and on GitHub a computer that connects to itself through a real SSH server, on Linux, Windows and Mac.

## 11. Second review of all code (2026-12-25)

About 125,000 lines were read again, and 113 mistakes were found and put right, 31 of them serious:

- **Images and labels are safe:** no export replaces, renames or deletes an image of the project; opening something else asks first; joining tracks and undo lose nothing.
- **Models learn what was labelled:** photos of phones are upright everywhere; objects of several pieces are one object; people without marked points keep their box; merged and changed datasets say truly which images are complete.
- **Drawing:** turned boxes follow the mouse, and grips have the same size at any zoom.
- **Another computer:** a line that breaks neither freezes the window nor ends the work.
- **Agents** stay inside the allowed folders also for recordings, versions, merges and network shares.

**Noted for later:** saving and opening of very large projects in the window's thread, counting anew after each edit, reading images on several threads for AI runs, and memory for files of gigabytes.
