// Derived from SONICOM FreeFieldComp 48 kHz, Engel et al., P0001-P0024 except multiples of four.
// https://axdesign.co.uk/tools-and-devices/sonicom-hrtf-dataset
// https://aes.org/publications/elibrary-page/?id=22128 and https://arxiv.org/abs/2507.05053
// Adaptation: smoothed relative levels, per-ear centered median, scaled and bounded.
// Coefficients: CC BY-SA 3.0 https://creativecommons.org/licenses/by-sa/3.0/
static constexpr double humanEq[2][2][9]={{{1.024489753e+00f,1.118119034e+00f,-2.793707245e+00f,-2.614207798e+00f,-1.725105733e+00f,5.263892828e-01f,1.130106059e+00f,1.862459485e+00f,1.040161155e+00f},
{4.418997606e-01f,1.874325830e+00f,-1.391559837e+00f,-2.962292109e-02f,1.282417399e+00f,2.907108363e-01f,1.241524287e+00f,-8.490956515e-01f,-2.940120651e+00f}},
{{2.500000000e+00f,2.500000000e+00f,-4.912035026e-01f,-3.446207466e+00f,-4.425556387e+00f,1.024094754e+00f,1.007300847e+00f,8.838236355e-01f,-2.128972985e+00f},
{9.658069732e-01f,6.705922432e-01f,6.595029411e-01f,6.857560286e-01f,7.136474661e-01f,3.068220538e-01f,1.902758182e+00f,-1.787457816e+00f,-4.326843535e+00f}}};
