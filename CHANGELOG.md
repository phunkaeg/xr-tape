# Changelog

## Unreleased

### Added

- Added opt-in [D3D11 stereo capture](docs/PIXEL_CAPTURE.md) upstream of the
  compositor. Use `Invoke-XrTape.ps1 -CaptureFrames` to record submitted eye
  rectangles and array slices as PPM images. The backend supports single-sample
  8-bit RGBA and BGRA swapchains in linear and sRGB formats.
- Added `xrtape_compare.py` to report exact eye-image equality, mean absolute
  linear RGB difference, and the fraction of changed pixels.
- Added full HUD quad metadata to the trace, including reference space, pose,
  size, eye visibility, flags, and swapchain subimage.
- Added an x86/x64 D3D11 integration probe for quad placement, cropped eye
  images, pipelined frames, and identical versus distinct eye content.
- Licensed XR-TAPE under MIT. Bundled OpenXR headers retain Apache-2.0.

### Fixed

- Correlated wait, begin, locate, and end records per session so an early wait
  for the next frame cannot overwrite the current frame's association.
- Flagged rejected frame calls, duplicate frame records, and missing end
  records. Geometry checks use accepted submissions.
- Made pose comparison reference-space aware. A pair without a compatible
  located sample is reported as unmeasured.
- Wrote API-layer manifests as BOM-free UTF-8 for OpenXR loader compatibility.

### Compatibility

- Trace schema 1 remains readable. New quad and image fields add evidence to
  existing traces. Older captures retain the evidence their recorder stored.
- D3D11 pixel capture defaults to off. Other graphics bindings continue to
  provide OpenXR wire tracing.
