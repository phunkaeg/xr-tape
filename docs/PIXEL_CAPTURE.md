# Stereo pixel capture

XR-TAPE can record the first stereo projection layer of each selected D3D11
frame. It copies the app's image before forwarding `xrReleaseSwapchainImage`
and uses the eye's rectangle and array index from the successful `xrEndFrame`.
This measures pixels as submitted, upstream of compositor reprojection.

```powershell
.\tools\build.ps1 -Architecture x64
.\tools\Install-XrTape.ps1 -Architecture x64
$run = .\tools\Invoke-XrTape.ps1 -Executable 'C:\path\to\app.exe' -CaptureFrames 2
py -3 .\tools\xrtape_compare.py $run.Trace
```

Capture defaults to off. `-CaptureFrames` accepts 0 through 16. Custom
launchers can set `XRTAPE_CAPTURE_FRAMES` in the child environment. Keep the
trace and its sibling PPM files together. Capture adds GPU copy/readback and
disk I/O on selected frames, so run timing measurements with capture disabled.

The comparator reports exact decoded equality, mean absolute linear RGB
difference, and the fraction of pixels with any changed RGB channel. It
linearizes sRGB formats and preserves the submitted crop. Use
`--require-distinct` for controlled tests with known distinct eye content.
That option exits 1 on identical pairs or missing evidence. Ordinary reports
describe measured differences. Interpret those differences against a
known-good scene and a deliberate mono control. Two different images can
still contain a stereo defect.

The current backend supports single-sample 8-bit RGBA and BGRA UNORM and sRGB
swapchains. It tracks the acquired image index independently from the eye's
array slice. Staging is capped at 128 MiB and readback polls with a 20 ms
deadline per eye. Unsupported graphics bindings, formats, protected images,
and readback failures emit explicit statuses. The comparator reports those
pairs as `SKIP`. D3D12, Vulkan, OpenGL and other bindings retain wire tracing.

## Verify the backend

Build both repositories. With matching x86 or x64 binaries, run:

```powershell
$sim = '..\xr-sim\build\x64-vs\bin\RelWithDebInfo'
$tape = '.\build\x64-vs\bin\RelWithDebInfo'
py -3 -B .\tools\test_pixel_capture.py "$sim\xrsim_probe.exe" "$sim\xrsim.dll" "$tape\xrtape_layer.dll"
```

The probe runs the actual API-layer and runtime DLLs through a loader-interface
test harness. It checks quad serialization, two different array slices with
identical pixels, distinct red/blue eyes, a cropped image rectangle, and a
capture-disabled run. No game or headset is required.
