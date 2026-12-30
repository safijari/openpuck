# Third-party code in SeriousPuck

Parts of the SeriousPuck XS code (Xbox One / Series mode, `make xs`) come from
or follow [GP2040-CE](https://github.com/OpenStickCommunity/GP2040-CE)
(`xgip_protocol` copied at revision `069d3108`), licensed under the **MIT
License** reproduced below.

| File | Relation to GP2040-CE |
|---|---|
| [xgip_protocol.cpp](xgip_protocol.cpp), [xgip_protocol.h](xgip_protocol.h) | copied from `src/drivers/shared/xgip_protocol.*`; the GIP command list moved in from `XBOneDescriptors.h`, GP2040-CE includes removed |
| [gip.cpp](gip.cpp), [gip.hpp](gip.hpp) | packet contents, timing and the raw auth relay follow `src/drivers/xbone/XBOneDriver.cpp`, `XBOneAuthUSBListener.cpp` and `headers/drivers/xbone/XBOneDescriptors.h` |
| [../../mode_xbone.cpp](../../mode_xbone.cpp) | USB identity and interface layout of GP2040-CE's Xbox One mode (PDP `0E6F:02A4`, interface `FF/47/D0`) |

[rumble.cpp](rumble.cpp) follows the rumble envelopes and trigger tones that
HiSkyZen wrote for OpenPuck in [PR #369](https://github.com/safijari/openpuck/pull/369);
the tone values are theirs, tuned on a Steam Controller. It is under the
repository's license.

The rest of SeriousPuck is part of OpenPuck and covered by the repository's
license. Keep this notice, and the MIT notice at the top of the `xgip_protocol`
files, when redistributing source or firmware built from it.

## MIT License (GP2040-CE)

```
The MIT License (MIT)

Copyright (c) 2024 OpenStickCommunity (gp2040-ce.info)

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```
