# Notices

Ryzentosh-CPU, Copyright (c) 2026 ownback and the Ryzentosh contributors. Licensed under MIT.

## Third-party notices

RyzentoshCPU.kext is compiled against vendored SDK headers (see PROVENANCE.md). Code from them (inline functions,
class layouts, constants) ends up in the binary, so their licences apply to the binary too. The release zip carries
both texts under `third_party/`:

- **Lilu** SDK headers, Copyright (c) 2016-2018, vit9696. BSD-3-Clause: `third_party/Lilu/LICENSE.txt` (zip: `third_party/Lilu-LICENSE.txt`).
- **VirtualSMC** SDK headers, Copyright (c) 2017, vit9696. BSD-3-Clause: `third_party/VirtualSMCSDK/LICENSE.txt` (zip: `third_party/VirtualSMC-LICENSE.txt`).

RyzentoshCPU.kext needs Lilu and VirtualSMC (upstream, BSD-3-Clause) loaded; they are not bundled with it. Its PlugIn,
RyzentoshCPUMCEBlock.kext, needs neither.
