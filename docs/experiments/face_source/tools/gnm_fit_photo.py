"""One local picture -> the 253 GNM identity numbers, with Google's own GLR landmarks, GMR regressor and fitter. Everything stays on this
machine: no download, no upload, CPU only. The picture and the numbers derived from it must not be committed. Only for invented faces or
people who agreed.   python -I gnm_fit_photo.py <face_source> <picture> <local out .npz> [steps]"""
import dataclasses, os, sys, time
import numpy as np

SRC, IMG, OUT = sys.argv[1:4]; STEPS = int(sys.argv[4]) if len(sys.argv) > 4 else 1200; sys.path.insert(0, SRC + "/gnm_prediction/src"); os.environ["JAX_PLATFORMS"] = "cpu"
from gnm.prediction import gnm_loader  # noqa: E402
from gnm.prediction.fitter import collection, first_order_fitter, forward, parameters  # noqa: E402
from gnm.prediction.fitter.losses import face_losses  # noqa: E402
from gnm.prediction.fitter.processors import box, gmr as gmr_p, image_io, intrinsics, landmark_weights, landmarks as lm_p, pipeline, pnp_initializer  # noqa: E402
from gnm.prediction.fitter.scenarios import collection_builder, presets, scenario  # noqa: E402
from gnm.prediction.predictors import gmr, landmarks  # noqa: E402
from gnm.prediction.predictors.detectors import iterative_detector  # noqa: E402
from gnm.shape import gnm_jax, gnm_numpy  # noqa: E402
import inspect  # noqa: E402

P = SRC + "/gnm_prediction/"; t0 = time.time()
from PIL import Image  # noqa: E402
im = np.asarray(Image.open(IMG).convert("RGB")); pad = im.shape[0] // 6; im = np.pad(im, ((pad, pad), (pad, pad), (0, 0)), mode="edge")  # the chin touches the border
small = landmarks.LandmarkModel.from_custom_dir(P + "glr_small"); big = landmarks.LandmarkModel.from_custom_dir(P + "glr"); g = gmr.GMRModel.from_custom_dir(P + "gmr", signature="inference_with_camera_to_image")
gnp = gnm_numpy.GNM.from_custom_file(SRC + "/gnm/gnm_head.npz")
gnm_loader._maybe_register_fitter_vertex_groups(gnp); gj = gnm_jax.GNM.from_gnm(gnp)
b = collection_builder.CollectionBuilder.from_scenario(scenario.Scenario.SINGLE_PERSON_IMAGE, gnm_np=gnp, image_processor=image_io.ImageProcessor.from_image(im))
st = tuple(dataclasses.replace(s, num_steps=STEPS, learning_rate=presets.warmup_cosine_schedule(STEPS)) for s in presets.single_image_preset())
fit = first_order_fitter.FirstOrderFitter(stages=st, forward_fn=lambda parameters, collection: forward.landmark_fitting_forward(gnm_jnp=gj, parameters=parameters, collection=collection), losses=face_losses.build_face_loss(gnm_np=gnp), verbose=False)
pre = pipeline.ProcessorPipeline(processors=(b.processors[0], box.IndependentImageBoxProcessor(detector=iterative_detector.IterativeDetector(model=small)), lm_p.DenseLandmarksProcessor(model=big, refinement_steps=0), *b.processors[1:], landmark_weights.OutOfFrameWeightsProcessor(), intrinsics.IntrinsicsFromImageSizeProcessor(), gmr_p.GMRProcessor(model=g, gnm_np=gnp), pnp_initializer.GNMPnPInitializer(gnm_np=gnp)))
obs, p0 = pre.process(collection.Collection(), parameters.FittingParameters()); print("landmarks and first guess %.0f s" % (time.time() - t0)); t0 = time.time()
obs, p1 = fit.process(obs, p0); print("fit %.0f s" % (time.time() - t0))
val = lambda x: np.asarray(getattr(x, "value", x)).astype("f4")
i0, i1, e1 = val(p0.gnm.identity).reshape(-1)[-253:], val(p1.gnm.identity).reshape(-1)[-253:], val(p1.gnm.expression).reshape(-1)[-383:]
np.savez(OUT, regressed=i0, identity=i1, expression=e1); print("identity rms: regressed %.2f, fitted %.2f, change %.2f" % tuple(np.sqrt((a ** 2).mean()) for a in (i0, i1, i1 - i0)))
