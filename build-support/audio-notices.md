## MPC Audio Renderer Edition

### MIT KEMAR

The spatial filters use measurements from Bill Gardner and Keith Martin, [HRTF Measurements of a KEMAR Dummy-Head Microphone](https://sound.media.mit.edu/resources/KEMAR.html), MIT Media Laboratory, 1994. Copyright 1994 MIT Media Laboratory. The authors require attribution for research and commercial use.

### SONICOM

Some filter coefficients use the [SONICOM HRTF Dataset](https://axdesign.co.uk/tools-and-devices/sonicom-hrtf-dataset) from the Audio Experience Design team at Imperial College London. See the [original study](https://aes.org/publications/elibrary-page/?id=22128) and the [extended dataset study](https://arxiv.org/abs/2507.05053).

The project adapted the measurements into ear response filters, smoothed relative EQ levels and opposite-speaker cancellation filters. The SONICOM-derived coefficients in `EarTarget.inc`, `HumanRearEq.inc` and `Cancellation.inc` are available under [Creative Commons Attribution-ShareAlike 3.0 Unported](https://creativecommons.org/licenses/by-sa/3.0/). The package contains these derived filters.
