# Mathematical Model of AC-4 A-JOC Decoding and Object Reconstruction

[Module](../README.en.md) · [中文推导](ac4-ajoc-decoder-math.md) · [Decoder session](../README.en.md#decoder-session-and-call-order) · [Object audio frames](../README.en.md#object-audio-frames) · [Object audio model](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/docs/object-audio.en.md)

AC-4 A-JOC (Advanced Joint Object Coding) represents a set of objects with fewer downmix signals and reconstruction parameters that vary over time and frequency. Suppose a band carries only the sum $x=s_1+s_2$ of two objects. For any signal $v$, the pair $(s_1+v,s_2-v)$ gives the same $x$. The downmix alone cannot uniquely determine the original stems. **Object reconstruction** estimates the waveforms using transmitted weights and decorrelation parameters. **Object audio metadata** (OAMD) describes their position, size, gain and binaural mode.

The decoder reconciles two units of time. Matrix updates occur in complex subband slots. Spatial and binaural commands take effect at output samples. Sections 1 and 2 define signal indices and processing order. Sections 3–7 derive object subbands from the core spectrum. Sections 8 and 9 place the synthesized waveforms and scene on one timeline. Section 10 gives verification methods and measured errors.

---

## 1. Coded frames, slots and object indices

### 1.1 Three units of time

The syntax and signal processing follow [ETSI TS 103 190-1 V1.4.1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf) (Part 1) and [ETSI TS 103 190-2 V1.3.1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf) (Part 2). The equations describe the module's `analytic` model, adaptive core and full 64-band output. Sample counts refer to one channel or object. Indices start at zero.

One `raw_ac4_frame` advances by $N$ internal samples. The quadrature mirror filter bank (QMF) advances one slot per 64 samples, giving $S=N/64$ slots per frame. Output runs at 48 kHz. Let $U/V$ be the ratio of delivered to internal samples. The [frame rate index](../src/toc.cpp) and [clock](../src/syntax.h) give the table below. $F$ counts coded frames of control delay and $h$ counts retained history slots.

| Rate index | $N$ | $S$ | $F$ | $h$ | $U/V$ |
|---|---:|---:|---:|---:|---|
| 0, 1 | 1920 | 30 | 1 | 6 | 1, 25/24 |
| 2, 13 | 2048 | 32 | 1 | 6 | 1 |
| 3, 4 | 1536 | 24 | 1 | 6 | 1, 25/24 |
| 5, 6 | 960 | 15 | 2 | 3 | 1 |
| 7 | 1024 | 16 | 2 | 3 | 1 |
| 8, 9 | 768 | 12 | 2 | 3 | 1 |
| 10 | 512 | 8 | 4 | 3 | 1 |
| 11, 12 | 384 | 6 | 4 | 3 | 1 |

For example, index 1 has 30 slots and delivers $1920\times25/24=2000$ samples. When a frame contains scene updates at different times, the [output stage](../src/timeline.cpp) may split this PCM into several object frames. Consequently `frame_samples` can differ from $N$.

### 1.2 Presentations, groups and substreams

The [table of contents parser](../src/toc.cpp) visits groups in first-presentation reference order and A-JOC substreams in slot order within each group. Each such substream is a path indexed by $g$. Physical substream indices locate payloads in the current frame. Every path retains its own downmix, spectral extension, matrix, filter and OAMD state.

If path $g$ produces $O_g$ full-band objects, local object $j$ occupies PCM plane

$$
p(g,j)=1+j+\sum_{a < g}O_a,\qquad 0\le j < O_g.
$$

Plane 0 is reserved for low-frequency effects (LFE). With 15 and 20 full-band objects on two paths, the first object of the second path occupies plane 16. Its scene index is 16 with LFE or 15 without it. Reordering payloads preserves this mapping. LFE signals from multiple paths are summed after their individual gains.

---

## 2. System model and processing order

### 2.1 From downmix to objects

Consider one slot and subband on one path. Let $I$ count full-band inputs, $O$ full-band outputs and $J$ decorrelation branches. The input is $X\in\mathbb C^I$ and the output is $Y\in\mathbb C^O$. The dry matrix $D$ maps inputs directly to objects. The projection $P$ feeds the branches and the mixing matrix $W$ distributes their outputs. Writing the stateful branch operations as $\mathcal D$ gives

$$
Y=DX+W\thinspace\mathcal D(PX),\qquad
D\in\mathbb R^{O\times I},\quad
P\in\mathbb R^{J\times I},\quad
W\in\mathbb R^{O\times J}.
$$

```mermaid
flowchart TB
    packet["raw_ac4_frame"] --> core["ASF / IMDCT"]
    packet --> control["A-SPX, D, W, P, gain"]
    packet --> scene["OAMD"]
    core --> analysis["Analysis QMF"]
    analysis --> spx["A-SPX"]
    control --> spx
    spx --> dry["DX"]
    spx --> wet["PX"]
    wet --> decor["Decorrelation"]
    decor --> mix["W"]
    control --> dry
    control --> wet
    dry --> sum["Y"]
    mix --> sum
    sum --> synth["Synthesis QMF"]
    analysis -->|LFE| synth
    synth --> output["ObjectAudioFrame"]
    scene --> output
```

[Part 2, Pseudocode 14a](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=80) specifies the variable downmix column order. In this implementation, for a fixed downmix or $I\le3$, column $i$ takes input $i$. Otherwise column $i$ takes input

$$
c(i)=\bigl(i+I-2-(I\bmod 2)\bigr)\bmod I .
$$

For $I=9$ the order is $6,7,8,0,1,2,3,4,5$. LFE bypasses A-SPX high-band generation and the object matrices.

### 2.2 Parameter updates and signal delay

The [pipeline](../src/pipeline.cpp) parses core, A-SPX and object parameters through a shared bitstream cursor. Differential symbols update the syntax references immediately. Decoded envelopes, matrix targets and levels act on the signal $F$ frames later. Following the timing in [Part 1, Table 188](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf#page=192), the module splits the total delay $D_s$ between a PCM delay $D_p$ and $h$ QMF slots, measured in internal samples.

$$
D_s=FN-\frac N2-288,\qquad D_p=D_s-64h .
$$

For index 13 the controls wait one frame. The signal waits $2048-1024-288-384=352$ samples and six more slots, for a total of 736 samples. For index 10 the controls wait four frames and $D_s=1504$ samples spans multiple frames. Draining the queue at the end therefore takes several zero-input steps.

Adaptive mode allows an input count change on an independent index 13 frame with a variable downmix, LFE and more than 17 full-band outputs. This resets the matrix differential references and preserves the histories of surviving channels. Old controls consume the delayed interval in the old column order before the new order takes over. A change in A-SPX activity resets the object rebuilder.

---

## 3. Core spectrum and time-domain overlap

### 3.1 Scale factor bands and inverse quantization

The [ASF decoder](../src/core/asf.cpp) reads codebook indices and run lengths by window group and scale factor band. One Huffman symbol yields four spectral lines for books 1–4 or two for books 5–11. Books with separate signs consume sign bits only for nonzero values. Magnitude 16 introduces an escape. For width $b$ and suffix $u$, the magnitude is $2^b+u$.

The first nonzero band uses an eight-bit scale factor $s$. Each following nonzero band adds the symbol from book 0 minus 60 to $s$. For signed quantized lines $q_k$, the reconstructed coefficients $C_k$ and mean band power $E$ are

$$
C_k=\mathop{\mathrm{sgn}}(q_k)|q_k|^{4/3}\thinspace 2^{(s-100)/4},
\qquad E=\frac{1}{|\mathcal B|}\sum_{k\in\mathcal B} C_k^2 .
$$

For example, $q_k=-8$ and $s=104$ give $C_k=-32$. With noise filling enabled, each nonzero band sets the reference to $r=1.44269504\ln E$ and resets the step count $d$ to zero. Leading empty bands use the first nonzero band's reference. A zero symbol $i$ from book 12 leaves an empty band silent and advances neither the count nor the generator. Otherwise set $d\gets d+i-17$ and scale the noise in this band by the factor below. The next band inherits the unclipped value of $d$.

$$
A=2^{(r+\min(56,\max(-64,d)))/2}.
$$

Each A-JOC substream initializes its own noise sequence per frame. The LFE, if present, draws first. The other channels continue in bitstream order. Let $f$ be the low eight bits of the frame sequence counter and $n$ the zero-based draw number. Write $255f+n$ as $255b+a$ with $0\le a<255$. Before reduction the two table addresses are

$$
u=\frac{a(a+1)}{2}+32386b,\qquad
v=\frac{(a+1)(a+2+2b)+255b(255+b)}{2}.
$$

Reduce both addresses modulo 256 and add the two table entries. The recurrence advances $a,b$ first, then adds $a$ to $u$ and $a+b+1$ to $v$. When $a$ wraps to zero, $u$ advances by one extra entry. This reaches the next starting address every 255 draws.

Joint coding processes channel pairs in the signalled order. Each operation uses the old values $u,v$ and $a=0.1\alpha$ to form $(1+a)u+v$ and $(1-a)u-v$ simultaneously. A channel can participate in later operations, so the order matters.

### 3.2 Reduced inverse transform

Let $L$ denote the full-rate spectral length of the current window and $M$ the number of analysis bands. The actual length is $n=LM/64$. Every coefficient with $k\ge n$ must be zero. The [inverse modified discrete cosine transform](../src/core/filterbank.cpp) (IMDCT) yields $2n$ samples.

$$
x_r=\frac{1}{L}\sum_{k=0}^{n-1}C_k
\cos\left[\frac{\pi}{n}\left(r+\frac12+\frac n2\right)\left(k+\frac12\right)\right],
\qquad 0\le r < 2n .
$$

The denominator remains $L$. Both $(L,M)=(2048,32)$ and $(1024,64)$ give $n=1024$, yet their FFT post-rotation factors $n/(2L)$ are $1/4$ and $1/2$. The implementation therefore keys the rotation tables by $(n,L)$.

### 3.3 Windowing and overlap-add

Adjacent windows align at their centers. The overlap width $m$ is the smaller of the two actual spectral lengths. Let $R=64m/M$ be the full-rate overlap width and $I_0$ the modified Bessel function of order zero. The Kaiser kernel and the rising half of the Kaiser–Bessel derived (KBD) window are

$$
K_i=I_0\negthinspace\left(\pi\alpha\sqrt{1-(2i/R-1)^2}\right),\qquad
w_j=\sqrt{\frac{\sum_{i=0}^{j} K_i}{\sum_{i=0}^{R'} K_i}},
\qquad 0\le j < R .
$$

Test the thresholds $1536,768,384,192$ in descending order. The first threshold no greater than $R$ selects the corresponding $\alpha$ from $3,4,4.5,5$. For $R < 192$ use 6. At $M=64$, $R'=R$. A reduced transform uses $R'=R-1$ and interpolates to $m$ sample centers. When the standard library lacks $I_0(x)$, the [window implementation](../src/core/kaiser.h) sums $t_0=1$, $t_i=t_{i-1}(x/(2i))^2$ until the double-precision sum stops changing or 64 iterations have run.

Let $\tilde w$ be the resulting window and $a_j,b_j$ the overlapping parts of the previous right half and the current left half. The analysis input is

$$
s_j=\frac{a_j\tilde w_{m-1-j}+b_j\tilde w_j}{32768},\qquad 0\le j < m .
$$

The right half of the current window remains available for the next overlap. This history belongs to each channel and survives coded frame boundaries.

---

## 4. Adaptive analysis and complex QMF

### 4.1 Choosing the analysis bandwidth

The adaptive core selects $M\in\lbrace 16,32,48,64\rbrace$ for full-band inputs and 8 for LFE. `--core-mode full` fixes $M=64$. Analysis consumes $M$ samples per slot. Synthesis always delivers 64.

The decoder scales the occupied line count of each short window to the longest window and takes the maximum over these counts and the A-SPX crossover requirement. It raises the rate immediately when the current bandwidth is insufficient. A lower candidate must persist before the decoder switches down, preventing repeated changes near a threshold. Each transition interpolates the overlap, QMF history and PCM delay line separately. For old length $n_0$ and new length $n_1$, output index $i$ corresponds to the old coordinate

$$
\xi_i=\left(i+\frac12\right)\frac{n_0}{n_1}-\frac12 .
$$

The folded part of the overlap is unfolded and reconstructed by symmetry. The PCM delay line holds $MD_p/64$ samples at the new rate alongside $9M$ samples of analysis history.

### 4.2 Windowing, folding and modulation

See [Part 1, QMF analysis](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf#page=194). Take the most recent $10M$ samples in reverse time order, $x_0,\ldots,x_{10M-1}$, with $x_0$ newest. Linearly interpolate the [640-point prototype](../src/core/qwin.h) $w$ at $64j/M$ to obtain $w_M[j]$. Folding every $2M$ samples gives five terms per sum.

$$
u_r=\sum_{a=0}^{4}x_{r+2Ma}w_M[r+2Ma],\qquad 0\le r < 2M .
$$

Let $\mathrm i^2=-1$. A pre-rotation, normalized inverse FFT and post-rotation give the complex subbands.

$$
Q_k=\frac{128}{2M}\sum_{r=0}^{2M-1}u_r
\exp\left[\mathrm i\pi\left(k+\frac12\right)
\left(\frac{r+1/2}{M}-\frac1{64}\right)\right],
\qquad 0\le k < M .
$$

Zero-fill the remaining $64-M$ bands. Each slot still holds a 64-element complex vector for high-band generation and reconstruction. With $M=48$, the inverse FFT has length 96. Bluestein's algorithm reduces it to a convolution of length at least $2\times96-1=191$. Padding to 256 allows reuse of Dekophony's [radix-2 FFT](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/module/rosella_binaural_renderer/src/fft.cpp).

---

## 5. A-SPX spectral extension

### 5.1 Envelopes and companding

[A-SPX in Part 1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf#page=201) estimates high-band structure from complex low bands and shapes its energy with envelopes. The [parameter parser](../src/core/aspx_parser.cpp) recovers the crossover, time boundaries, frequency groups, noise ratios and harmonic flags. Every delayed envelope retains its own frequency tables. For a coupled pair, let $E$ be the common power and $p$ the left-to-right power ratio. Solving $E_L+E_R=2E$ and $E_L/E_R=p$ gives

$$
E_L=\frac{2Ep}{1+p},\qquad E_R=\frac{2E}{1+p}.
$$

The parser doubles balance codes before accumulating differences across frequency or time. It checks each reconstructed index before dequantization. Both endpoints are inclusive.

| Envelope | Level index | Balance index |
|---|---|---|
| Signal, 1.5 dB | −24 to 70 | −24 to 48 |
| Signal, 3 dB | −12 to 35 | −12 to 24 |
| Noise | 0 to 29 | 0 to 24 |

If any band falls outside its range, the parser finishes reading the envelope and invalidates the corresponding reference. Signal and noise have separate references. Time-differential (DT) envelopes that depend on a lost reference remain unavailable until a valid frequency-differential (DF) envelope restores it, even within the same frame. Syntax errors such as truncated input still fail decoding.

If either envelope required for a slot is unavailable, the slot retains the core spectrum and both the noise and sine sequences advance as usual. A noise envelope can span several signal envelopes and extend into the next frame. For a coupled pair, loss of either level or balance affects the corresponding interval on both channels. Other independent channels and A-JOC groups continue normally.

The [high-band generator](../src/core/aspx.cpp) first applies low-band companding over the selected slots. Write $B_k=-\exp[\mathrm i\pi(k+1/2)/128]$, $z_k=B_kQ_k$, $a_k=|\Re z_k|$ and $b_k=|\Im z_k|$. With $K$ bands below the crossover, the level estimate is

$$
\ell=\frac{0.9105}{K}\sum_{k=0}^{K-1}
\left(\max(a_k,b_k)+\frac12\min(a_k,b_k)\right).
$$

With independent companding the gain is $2^{20/13}\ell^{7/13}$. Interval averaging takes the mean level before exponentiation. Synchronous processing first averages $\ell^{7/13}$ across inputs, then uses the shared gain per slot or averaged over the interval as signalled.

### 5.2 Second-order complex prediction

Scale the companded low bands to $L_{t,p}=32768Q_{t,p}$. For source band $p$, sample every other slot to form columns $x,y,z$ from $L_{t,p},L_{t-2,p},L_{t-4,p}$. History supplies the four preceding slots. Seek complex $a,b$ minimizing $\lVert x+ay+bz\rVert^2$. With inner product $\langle x,y\rangle=\sum_t x_t\overline{y_t}$, first eliminate the direction of $y$.

$$
u=x-y\frac{\langle x,y\rangle}{\langle y,y\rangle},\qquad
v=z-y\frac{\langle z,y\rangle}{\langle y,y\rangle}.
$$

The residual $u+bv$ is orthogonal to $v$. Solve for $b$, then impose orthogonality of the full residual to $y$ to obtain

$$
b=-\frac{\langle u,v\rangle}{\langle v,v\rangle},\qquad
a=-\frac{\langle x,y\rangle+b\langle z,y\rangle}{\langle y,y\rangle}.
$$

This avoids subtracting nearly equal covariance products for narrowband signals. When $y=0$, omit the projection and set $a=0$. For column length $n$ and double-precision machine epsilon $\epsilon$, set $b=0$ if $\lVert v\rVert^2\le(n\epsilon)^2\max(\lVert y\rVert^2,\lVert z\rVert^2)$. If either coefficient reaches magnitude 4, discard both.

The previous and current inverse filtering modes select a target $c$. A falling value gives $\gamma=(3c+\gamma_{\rm old})/4$ and a rising one gives $\gamma=(29c+3\gamma_{\rm old})/32$. Values below $1/64$ become zero. Target band $k$ mapped to source $p$ receives

$$
H_{t,k}=\frac{B_p}{4B_k}F_p
\left(L_{t,p}+\gamma a L_{t-2,p}+\gamma^2 b L_{t-4,p}\right).
$$

Unmapped bands start at zero. Each source band needs only one set of predictor coefficients. $F_p$ defaults to 1. It follows the low-band spectral shape when both `--signalled-preflat` and the bitstream enable pre-flattening.

### 5.3 Power allocation and amplitude synthesis

Within one envelope compute $\widehat E_k=\mathop{\mathrm{mean}}\nolimits_{t}\lvert H_{t,k}\rvert^2$. When frequency interpolation is disabled, bands in a group share the group mean estimate. For target power $P_k$ and noise ratio $r_k$, the signal and noise budgets are

$$
T_k=\frac{P_k}{1+r_k},\qquad N_k=r_kT_k .
$$

Harmonic center bands receive sinusoidal power $S_k=T_k$. Elsewhere $S_k=0$. The added noise power is $R_k=0$ in transient envelopes and at harmonic centers. Elsewhere it is $N_k$. Let $A$ denote the presence of a harmonic center in this frequency group and $B$ a transient in this envelope. The predicted signal receives power gain

$$
G_k=\frac{1}{1+\widehat E_k}
\begin{cases}
N_k & A,\\
P_k & \neg A\ \land\ B,\\
T_k & \neg A\ \land\ \neg B .
\end{cases}
$$

Each limiter region has budget $P=\sum P_k$ and estimate $E=\sum\widehat E_k$. Let $\lambda$ equal 1 with limiting enabled and 32768 otherwise. The ceiling is $C=\min(2^{33},1.41254^2\lambda P/E)$, or $2^{33}$ for $E=0$. Write $G'_k=\min(G_k,C)$ and $\eta_k=G'_k/G_k$, taking $\eta_k=1$ for $G_k=0$. The compensation factor is

$$
b_{\rm env}=\min\left(1.584893192^2,\thinspace
\frac{P}{0.5+\sum_k(\widehat E_kG'_k+S_k+\eta_kR_k)}\right).
$$

Multiply the three powers by the compensation factor and take square roots. Let $\phi_{t,k}$ cycle through four unit phases, conjugated on odd bands, and let $\nu_{t,k}$ denote the 512-entry complex noise sequence. The resulting subband is

$$
\widehat Q_{t,k}=\frac{\sqrt{b_{\rm env}}}{32768}
\left(\sqrt{G'_k}H_{t,k}+
\overline{B_k}\left(\sqrt{S_k}\phi_{t,k}+\sqrt{\eta_k R_k}\nu_{t,k}\right)\right).
$$

Time interleaving preserves selected slots. Frequency interleaving may add the original band before harmonic onset. Other positions use the new value. Samples beyond this frame carry their replacement flags into the next frame and are consumed once, even if A-SPX ends. These energy constraints apply to high-band generation. Final object PCM retains peaks above full scale.

---

## 6. A-JOC matrix decoding and interpolation

### 6.1 From parameter bands to 64 subbands

The [matrix parser](../src/ajoc/matrices.cpp) reads zero to two targets per frame. Each target specifies a starting slot and a duration of 1–64 slots. The number of decorrelation branches $J$ ranges from 0 to 7. Object presence, branch enables and sparse masks determine which coefficients consume bits. Omitted rows at a target are zero. Sparse matrices skip disabled branches. For dense matrices the decoder first tries omitting disabled columns. If the matrix, dialogue or object metadata fails to parse, the decoder retries from the original predictors with all columns as in Part 2 §6.2.5.3. The retry must parse the complete suffix with less than one byte remaining. Disabled columns can update differential references but have zero synthesis gain.

The available parameter band counts are $23,15,12,9,7,5,3,1$. The [band map](../src/ajoc/ajoc_tables.h) assigns subband $k$ to parameter band $b(k)$. Let $q_b$ be the quantized code, $z$ the zero point and $\Delta$ the step. The [coefficient decoding process in Part 2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=83) gives the real weight

$$
a_k=(q_{b(k)}-z)\Delta .
$$

| Quantization | Dry zero | Wet zero | $\Delta$ |
|---|---:|---:|---:|
| Fine | 50 | 20 | $205/2048$ |
| Coarse | 25 | 10 | $205/1024$ |

Frequency coding starts with an absolute code and then adds differences to the preceding band of the current target. Time coding uses the previous value $q_b^{\rm prev}$ of the same band. For Huffman difference $\delta_b$, the two recurrences are

$$
q_b^{(f)}=(q_{b-1}+\delta_b)\bmod(2z+1)\quad (b>0),
\qquad q_b^{(t)}=q_b^{\rm prev}+\delta_b .
$$

Missing time references and values outside $[0,2z]$ are errors. A frame without an update immediately after a two-target frame restores the first target as the differential reference. Any ongoing mixing ramp continues to advance in slot time.

### 6.2 Projection and linear ramps

Each target first constructs the [decorrelation input matrix](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=91) from the dry and wet matrices. The absolute value applies elementwise to $W$.

$$
P=|W|^{\mathsf T}D,\qquad P_{ji}=\sum_{o=0}^{O-1}|W_{oj}|D_{oi}.
$$

The [rebuilder](../src/ajoc/reconstruction.cpp) interpolates $D,W,P$ independently. Write $C$ for any coefficient, $C_0$ for its value just before the ramp, $C_1$ for the target and $R$ for the duration. Starting at slot $t_0$, the default advances the coefficient before using it.

$$
C(t_0+n)=C_0+\min\left(1,\frac{n+1}{R}\right)(C_1-C_0),
\qquad n\ge0 .
$$

**Example.** Consider one input, one output and one branch. Let $D$ rise from 1 to 2 and $W$ from 0 to 1. The projection endpoints are 0 and 2. Over four slots $P$ takes the values $0.5,1,1.5,2$. Projecting the interpolated $D,W$ would give $1.5\times0.5=0.75$ in the second slot because multiplying the two slopes introduces a quadratic term.

A new target interrupts a ramp at its current value. Newly added input columns start at their target values. Processing runs in groups of up to eight slots, split at target boundaries. It preserves successive slope additions and sums dry inputs before branch outputs. Only a trailing range of high bands with zero coefficients at both endpoints can be skipped.

---

## 7. Decorrelation branches and strict all-pass filters

### 7.1 Delay and phase

For branch $j$, slot $t$ and band $k$, write $x_{t,k}=(P_{t,k}X_{t,k})_j$. Following [decorrelation in Part 1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf#page=235) and [A-JOC branch processing in Part 2](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=88), the [implementation](../src/ajoc/reconstruction.cpp) selects a set of real coefficients by $(2j)\bmod3$ and an order $L$ by subband.

| Band $k$ | Order $L$ | Pure delay $d=14-L$ (slots) |
|---|---:|---:|
| 0–6 | 7 | 7 |
| 7–22 | 4 | 10 |
| 23–63 | 2 | 12 |

Omit the band index and let $a_0=1$. The strict all-pass form reverses the denominator coefficients to obtain the numerator. The recurrence and transfer function are

$$
v_t=\sum_{r=0}^{L}a_{L-r}x_{t-d-r}-\sum_{r=1}^{L}a_r v_{t-r},
\qquad
A(z)=\sum_{r=0}^{L}a_r z^{-r},\qquad
H(z)=z^{-d}\frac{z^{-L}A(z^{-1})}{A(z)} .
$$

On the unit circle $z=\exp(\mathrm i\omega)$, real coefficients imply $A(z^{-1})=\overline{A(z)}$. Both delay factors have unit modulus, so $|H(z)|=1$. For example, branch 0 in the highest region uses $a=(1,0.5773,0.3321)$ and numerator $(0.3321,0.5773,1)$. A unit impulse from rest gives zero for the first 12 slots and 0.3321 at slot 12.

### 7.2 Transient suppression

To limit transient spreading, each branch tracks input energy in 15 parameter bands. Let $e_t=\sum_{k\in\mathcal B}|x_{t,k}|^2$. The peak $p_t$, smoothed energy $s_t$ and smoothed difference $d_t$ start at zero.

$$
\begin{aligned}
p_t&=\max(0.76592833836465\thinspace p_{t-1},e_t),\\
s_t&=0.75s_{t-1}+0.25e_t,\\
d_t&=0.75d_{t-1}+0.25(p_t-e_t).
\end{aligned}
$$

Use $g_t=s_t/(1.5d_t)$ if $1.5d_t>s_t$ and $g_t=1$ otherwise. The signal sent to $W$ is $g_tv_t$. Feedback always stores $v_t$. Thus unit magnitude describes the all-pass section alone. The complete branch can attenuate the signal. A disabled branch retains its filter history while ramps for declared rows continue to advance.

---

## 8. Levels, synthesis QMF and output rate

### 8.1 Dialogue normalization and group gain

In the [presentation levels](../src/toc.cpp), the seven-bit dialogue field $d$ denotes $-d/4$ dBFS. Let $T$ be the target in dBFS and $c$ the group gain code. The amplitude gain sent to synthesis is

$$
g=g_{\rm dial}g_{\rm group},\qquad
g_{\rm dial}=\begin{cases}
1 & T=0,\\
10^{(T+d/4)/20} & -31\le T\le-1,
\end{cases}
\qquad
g_{\rm group}=\begin{cases}
10^{-c/80} & 0\le c < 63,\\
0 & c=63 .
\end{cases}
$$

For example, $d=80$ represents −20 dBFS. Targeting −31 dBFS changes the level by −11 dB. With $c=4$ the group loses another 1 dB, giving $10^{-12/20}\approx0.251189$. Group gain remains active when dialnorm is bypassed. A reuse flag retains the preceding vector of group codes. The gain travels with the delayed controls and applies to the group's objects and LFE. OAMD object gain remains in the scene for downstream application once.

### 8.2 Synthesis from complex subbands

Each object maintains a separate [synthesis history](../src/core/filterbank.cpp). Write $Y_{t,k}$ for complex subband $k$ in slot $t$ and $g_t$ for the aligned gain. Modulation produces 128 real values.

$$
v_{t,r}=\frac{g_t}{64}\Re\sum_{k=0}^{63}Y_{t,k}
\exp\left[\mathrm i\pi\left(k+\frac12\right)\frac{2r-255}{128}\right],
\qquad 0\le r < 128 .
$$

A circular buffer retains ten rows. Even delays use the first half of a row and odd delays the second. Weighting by the prototype from Section 4 produces 64 samples per slot.

$$
y_{64t+r}=\sum_{j=0}^{9}w_{64j+r}\thinspace v_{t-j,64(j\bmod 2)+r},
\qquad 0\le r < 64 .
$$

For an impulse sent through 64-band analysis and straight back through synthesis, the peak falls at index 577. Adding half a core frame and the alignment delay, then removing $L_{\rm trim}$ samples of output trim, gives the internal command origin for frame zero.

$$
A=\frac N2+577+D_s-L_{\rm trim}.
$$

Default delivery removes the first $D_s$ samples and drains the same length with zero input at the end. `--keep-delay` sets $L_{\rm trim}=0$ and retains the causal delay within the total coded duration. For index 13 the two origins are $1024+577=1601$ and $1601+736=2337$.

### 8.3 Resampling by 25/24

Only rate indices 1 and 4 require conversion. The [output timeline](../src/timeline.cpp) uses a centered 501-tap filter across the entire program. Define $\mathop{\mathrm{sinc}}(x)=\sin(\pi x)/(\pi x)$ with value 1 at zero. For $-250\le i\le250$ let

$$
w_i'=I_0\left(12\sqrt{1-(i/250)^2}\right)\mathop{\mathrm{sinc}}(i/25),
\qquad h_i=\frac{25w_i'}{\sum_{r=-250}^{250}w_r'} .
$$

Set $h_i=0$ outside this range. For delay-compensated internal PCM $x_j$, sample $m$ on the output grid is

$$
y_m'=\sum_j x_j h_{24m-25j}.
$$

Packet boundaries retain the required ten internal samples on each side. Only the program boundaries use zero extension. The centered filter adds no shift to the command origin. The edit window crops the output grid. Finally each plane is converted from double precision to float32 and checked for finite values.

---

## 9. OAMD scenes and per-object binaural modes

### 9.1 Effective command sample

The [OAMD parser](../src/ajoc/oamd.cpp) maintains common configuration, downmix timing and upmix object state separately. Upmix timing may be explicit or inherited from common or downmix timing. Each side reads its own block count. A dependent packet can explicitly signal zero updates while the existing scene and ramps continue. An independent packet clears the previous dialogue configuration. With element offset $e$ and six-bit block code $q$, the within-frame offset is $u=e+32q$. Let $B$ be the MP4 edit start on the output grid, with $B=0$ for raw streams. A command from coded frame $f$ takes effect at sample

$$
t=\left\lfloor\frac{U(fN+A)+V/2}{V}\right\rfloor+u-B .
$$

Only the frame origin is converted. Offsets and ramp durations already count delivered samples. For example, the default internal origin at index 1 is $960+577=1537$. Its output origin is $\lfloor(25\times1537+12)/24\rfloor=1601$. A 64-sample offset in frame zero of an uncut stream therefore lands at $1601+64=1665$.

The [object frame](../README.en.md#object-audio-frames) carries spatial time as `pts_samples + blocks[0].block_offset_samples + object_delay_samples`. When an initial headphone mode covers pre-roll, the first block offset is zero and the spatial delay places the target at its original time. For adjacent commands $t_1 < t_2$ within the same PCM interval, the split at $t_1+\lceil(t_2-t_1)/2\rceil$ gives each slice at most one scene update. Every PCM sample belongs to exactly one slice.

### 9.2 Position, gain and ramps across groups

Position combines coarse coordinates $x_c,y_c,z_c$ and refinements $e_x,e_y,e_z$. Each refinement defaults to zero or takes one of $1,2,-1,-2$ when present.

$$
x=\frac{\max(0,5x_c+e_x)}{310},\qquad
y=\frac{\max(0,5y_c+e_y)}{310},\qquad
z=\frac{5z_c+e_z}{75}.
$$

The shared scene quantizes coordinates and size with $Q(v)=\mathop{\mathrm{round}}(32767\mathop{\mathrm{clamp}}(v,-1,1))$. Gain $G$ in dB maps to the integer $\mathop{\mathrm{round}}(4096\times10^{G/20})$. Unity is 4096 and silence is zero. Gain code `11` copies the resolved gain of the preceding object in the same update block, including a default, held or muted value. The decoder uses silence when there is no predecessor.

For an upmix containing a bed, metadata follows reconstruction order. Pseudocode 15 in Part 2 §5.7.2.3 inserts LFE after the declared left, right and centre channels. Gain copies follow that order. The delivered frame moves LFE and its trim bypass flag to slot zero.

Simultaneous path updates with equal durations retain their original targets and durations. For asynchronous updates, the timeline takes the union of commands and ramp endpoints. A continuous attribute moving from $v_0$ to $v_1$ over $R>0$ samples starting at $t_0$ has value at boundary $n$ given by

$$
v(n)=\mathop{\mathrm{round}}\left(v_0+(v_1-v_0)
\mathop{\mathrm{clamp}}\left(\frac{n-t_0}{R},0,1\right)\right).
$$

All paths then share a `BlockTiming` describing the segment duration and endpoint. Zero duration reaches the target immediately. When an edit cuts through a ramp, sample zero receives the value at the cut, followed by the remaining segment. For a 512-sample ramp from 0 to 32000 cut after 128 samples, the initial value is 8000 and the remaining 384 samples reach 32000.

### 9.3 Binaural overrides and holds

[Part 2, Tables 120a and 120b](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=203) define the common headphone operation. [Table 121](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf#page=204) defines per-object modes. Parsing the common extension first consumes the trim and variable-length bed downmix fields. Code 3 has different meanings in the common operation and object mode fields.

| Code | Common operation (3 bits) | Object mode (2 bits) |
|---|---|---|
| 0 | Force Off | Off |
| 1 | Force Near | Near |
| 2 | Force Far | Far |
| 3 | Use per-object settings | Mid |
| 4–7 | Reserved, reported as unsupported | Outside the field range |

A new common configuration without a headphone operation forces Mid. An absent common configuration preserves the previous one. The first block of an independent frame begins with Mid for each object. Subsequent blocks retain the previous state when no value is supplied. After common overrides, only full-band objects carry modes. LFE is handled separately.

The [timeline](../src/timeline.cpp) removes repeated commands per object after pre-roll and edits. If an object receives mode $m_i$ at $t_i$, its effective mode is

$$
m(n)=m_i,\qquad t_i\le n < t_{i+1}.
$$

The last command holds to the program end. An absent `binaural_mode` preserves the current value. A mode changes at the command sample even during a position ramp. A non-Mid command at offset zero of the first packet also covers transform pre-roll.

**Two-frame example.** The [clock test](../tests/test_timeline.cpp) uses index 13. The first packet signals Near and Off at offsets 0 and 31, and the next signals Far at offset 0. All three commands carry 512-sample spatial ramps.

| Command | Uncut, $B=0$ | First packet removed, $B=2048$ |
|---|---|---|
| Near | 0 covers pre-roll. Position and gain apply at 1601 | Ends before the cut |
| Off | $1601+31=1632$ | 0 inherits the active state at the cut |
| Far | $2048+1601=3649$ | $3649-2048=1601$ |

### 9.4 Binaural rendering and master tracks

[Rosella](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/module/rosella_binaural_renderer/docs/rosella-binaural-math.en.md#23-per-object-modes-and-filter-state) routes object samples to the current mode before analysis. Near, Mid and Far retain separate filter histories. Off uses equal-power stereo dry panning. Existing room responses continue to decay after a switch. Speaker rendering uses the original objects and spatial scene.

The [master exporter](https://github.com/TheM14/Dekophony/blob/1a86f8bb4e303f7da4b7dc3572246d28483bde12/module/atmos_master_exporter/docs/object-export.en.md#dynamic-binaural-modes-and-physical-tracks) allocates tracks for modes that occur in the delivered interval. Let $B_{\rm bed}$ count bed channels and $M_j$ be the set of modes used by object $j$ over nonempty intervals. The total track count $K$ and the PCM for each mode track satisfy

$$
K=B_{\rm bed}+\sum_j |M_j|,\qquad
x_{j,m}[n]=\begin{cases}
x_j[n] & m_j(n)=m,\\
0 & m_j(n)\ne m .
\end{cases}
$$

Mid → Near → Mid uses two physical tracks. Their samplewise sum recovers the object at the same level while its logical index and PCM plane remain unchanged. ADM DBMD stores 3 for Mid. DAMF writes `undefined` to `binauralRenderMode`, so the receiving application's defaults affect how it displays this mode. LFE always uses Off.

---

## 10. Numerical verification

### 10.1 Implementation choices and comparison modes

The equations above use double-precision real and complex values. FFT complex products and QMF window products use Dekophony's [SIMD kernels](https://github.com/TheM14/Dekophony/tree/1a86f8bb4e303f7da4b7dc3572246d28483bde12/module/rosella_binaural_renderer/src/simd). Set `DEKOPHONY_SIMD=scalar` before starting the process to check the scalar path. The following options vary specific parts of the calculation.

- `--dsp-mode packed` simulates selected fixed-point operations, including coefficient quantization, predictor decisions and energy truncation. Separate quantization of the denominator and numerator residuals in the decorrelator removes the premise of the strict all-pass proof.
- `--dsp-mode published` allows comparison with published formulas. For example, it omits the $1/4$ factor in Section 5 and uses $1.5(d_t+10^{-9})$ as the denominator during attenuation in Section 7.
- `--bandwidth full` uses all 64 bands by default. The `objects` and `extended` settings cap the dry and projection input bands at 48 and 53 for index 13, 45 and 50 for indices 2, 7 and 10, and 50 and 55 otherwise. The A-SPX frequency tables stay unchanged.

### 10.2 Error metric and test coverage

Let $x_{j,n}$ be reference sample $n$ of object $j$ and $\hat x_{j,n}$ the result under test. Maximum absolute error avoids division by silence and prevents cancellation between objects.

$$
E_{\max}=\max_{j,n}\left|x_{j,n}-\hat x_{j,n}\right|.
$$

| Test | Checks |
|---|---|
| [Codebooks and signal processing](../tests/test_decoder.cpp) | Huffman leaves and bit offsets, noise fill addresses and relative levels, single-line IMDCT, QMF impulse, projection, block and slot mixing, steady-state DC gain of seven branches and A-SPX tails |
| [A-SPX envelopes](../tests/test_aspx.cpp) | Accumulated index limits, recovery across multiple envelopes, balance transitions, generator phase, deferred slots and truncated input |
| [Filter bank](../tests/test_filterbank.cpp) | Analysis at 8, 16, 32, 48 and 64 bands, multi-line IMDCT, synthesis gain changes and ten-row history wrap. Error against direct sums below $10^{-11}$ |
| [Groups](../tests/test_groups.cpp) | Payload reordering, isolation and recovery after out-of-range A-SPX indices, gain reuse and mute, asynchronous commands, common and per-object modes, LFE, rejection of duplicate references and channel-based input |
| [Clocks](../tests/test_timeline.cpp) | All 14 rate indices, two impulses across a packet boundary, 25/24 phase, position ramps and binaural changes across edits |
| [Internal PCM](../tests/test_pcm.cpp) | Error below $10^{-7}$ against a float64 reference at the same rate |
| [Object frames](../tests/test_frames.cpp) | Delivered PCM error below $10^{-6}$, position, size and gain within half a quantization step, exact integer sample times and object indices |

The [test input conventions](../README.en.md#tests) describe the optional reference files. Synthetic clock tests cover time conversion and delivery. Coverage of encoded combinations depends on the streams supplied.

### 10.3 Initial measurements

The Windows x64 Release build used adaptive analysis, `analytic`, all 64 bands and dialnorm bypass. The reference was the double-precision Python implementation with matching options. The table gives maximum absolute error per set to three significant digits.

| Test input | Internal double PCM | Delivered float32 PCM |
|---|---:|---:|
| 25 short sync streams | $9.76\times10^{-14}$ | $1.49\times10^{-8}$ |
| 4 complete MP4 tracks | $7.44\times10^{-15}$ | $1.49\times10^{-8}$ |
| 2 constructed dual-group streams, each with 35 full-band objects and LFE | $1.00\times10^{-14}$ | $7.45\times10^{-9}$ |

The dual-group cases exchanged physical indices between packets, used shared or independent OAMD and retained or updated group gains. Four short streams and four complete MP4 tracks also exercised ADM BWF, DAMF, 7.1.4 speaker and static Mid binaural output. Readback covered ADM AXML, CHNA and DBMD, the DAMF manifest, CAF and events, and each master track against the object WAV under matching quantization. Rendering checks covered channel counts, duration, finite samples and non-silent output.

After aligning the time origins, two complete programs with dynamic binaural modes matched the Python reference for object index, mode and effective sample on 102 and 916 commands respectively. With a 7.1.2 bed, both master formats produced 53 tracks for the first program and 90 for the second. Samplewise readback checked mode routing, 24-bit PCM and LFE. Exported spatial metadata has its own control grid and requires separate checks from the object frames. These tests did not cover import into third-party workstations.
