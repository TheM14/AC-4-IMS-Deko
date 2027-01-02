# Mathematical Model of AC-4 IMS Decoding and Binaural Rendering

[简体中文](ac4-ims-math.md) · [Build and run](../README.en.md#build-and-run) · [Modules and data flow](../README.en.md#modules-and-data-flow) · [Player integration](../README.en.md#player-integration)

After spectral decoding and high-frequency reconstruction, each channel of an AC-4 IMS frame contains 32 time slots of 64 complex subbands. Stereo synthesis converts the two signals directly to PCM. Binaural rendering first applies a time-varying matrix from the bitstream to obtain direct sound for each ear and a shared room send. It then adds the room response to each ear. Both outputs share a sample clock.

[ETSI TS 103 190-1 V1.4.1, clauses 4 and 5](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319001/01.04.01_60/ts_10319001v010401p.pdf) describes the core syntax and filter banks. [ETSI TS 103 190-2 V1.3.1](https://www.etsi.org/deliver/etsi_ts/103100_103199/10319002/01.03.01_60/ts_10319002v010301p.pdf) covers presentations and substream groups for immersive audio. The equations below follow the double-precision path in the [C++ decoder](../src/decoder.cpp). The grouping of EMDF payload 18, matrix normalization constant and pHRTF room parameters are specific to the configuration implemented here.

---

## 1. Sample Clock and Bitstream Boundaries

The sample rate is $F_s=48000\,\mathrm{Hz}$ and the frame rate index is 13. Each frame contains 2,048 samples per channel and lasts $2048/F_s=42\tfrac{2}{3}\,\mathrm{ms}$. The quadrature mirror filter bank (QMF) advances one time slot per 64 output samples, or 750 slots per second. All indices start at zero.

| Symbol | Meaning | Range or relation |
|---|---|---|
| $f,t,n$ | Coded frame, global time slot, sample index per channel | $f=\lfloor t/32\rfloor$, $n=64t+p$, $0\le p<64$ |
| $i,e$ | Input channel, output ear | $0=L$, $1=R$ |
| $k,b,h$ | QMF band, IMS parameter band, hybrid band | 0–63, 0–18, 0–76 |
| $X_i[t,k]$ | Reconstructed stereo subband sample | $32\times64$ complex values per channel per frame |

The [sync frame reader](../src/bitstream.cpp) reads a 16-bit length after AC40 or AC41. A value of `0xFFFF` selects the following 24-bit length and extends the header from 4 to 7 bytes. AC41 adds a two-byte CRC. The CRC-16 remainder from the length field through the checksum must be zero. The [MP4 demultiplexer](../src/mp4.cpp) supplies a `raw_ac4_frame` at each sample boundary.

The table of contents (TOC) specifies the presentation, substream groups and substream sizes. The decoder accepts bitstream version 2 and one version 2 presentation. The selected group contains a single pair in channel mode 5 or 6 without HSF. A `stereo_codec_mode` of 0 selects SIMPLE. Mode 1 also carries A-SPX configuration, companding controls and high-frequency envelopes.

If `audio_size` specifies $L$ bytes starting at bit offset $p_0$, the spectral decoder reads within $[p_0,p_0+8L)$. In binaural mode, metadata parsing begins at the end of that interval. The decoder skips the `tools_metadata_size` bits of dialogue enhancement metadata without applying dialogue gain. The following EMDF presence flag is outside this bit count.

The decoder follows the payload IDs and lengths to EMDF payload 18. Its first bit can fall inside a byte. Rounding up to the next byte would discard parameter bits.

---

## 2. From Quantized Spectra to Complex Subbands

### 2.1 Inverse Quantization and Noise Filling

The [ASF decoder](../src/asf.cpp) recovers signed indices $q_j$ and a scale factor $s$ for each scale factor band in a window group. Spectral line $j$ is

$$
C_j=\operatorname{sgn}(q_j)\,|q_j|^{4/3}\,2^{(s-100)/4}.
$$

An increase of 4 in the scale factor doubles the amplitude. The [ASF tables](../src/asf_tables.h) store common magnitudes and scale factors. For each nonempty band $\mathcal B$, the mean power and the log power used for noise filling are

$$
E_{\mathcal B}=\frac{1}{\lvert\mathcal B\rvert}\sum_{j\in\mathcal B} C_j^2,
\qquad \lambda=1.44269504\ln E_{\mathcal B}.
$$

With noise filling enabled, the first nonempty band initializes $\lambda$, or the decoder uses $-1000$ if all bands are empty. The relative step count $d$ starts at zero. Each nonempty band updates $\lambda$ and resets $d$ to zero. An empty band stays silent for a fill index $u=0$. Otherwise the decoder adds $u-17$ to $d$ and scales the noise by $2^{(\lambda+\operatorname{clamp}(d,-64,56))/2}$. The next band uses the full accumulated $d$. Both channels consume the same sequence in decoding order, seeded by the frame sequence number.

### 2.2 Inverse Stereo Matrix and Time-Domain Overlap

After degrouping, independently coded channels can use different window sequences. Jointly coded channels share band boundaries. For spectral lines $u_j,v_j$ in a prediction band, the decoder recovers $\alpha_q$ from the coded differences and applies

$$
\begin{bmatrix} C_{L,j}\\C_{R,j}\end{bmatrix}
=
\begin{bmatrix}1+\alpha & 1\\1-\alpha & -1\end{bmatrix}
\begin{bmatrix} u_j\\v_j\end{bmatrix},
\qquad \alpha=0.1\,\alpha_q .
$$

Setting $\alpha=0$ gives the mid/side sum and difference. Bands without joint processing use the identity matrix.

Let $N$ be the number of coded lines in a block and $M\in\{16,32,48,64\}$ the number of core samples per slot. A block produces $N'=NM/64$ new samples. All lines with $j\ge N'$ must be zero. The [IMDCT](../src/transforms.cpp) uses the shorter grid while retaining the coded length $N$ for normalization.

$$
u[m]=\frac{1}{N}\sum_{j=0}^{N'-1} C_j
\cos\!\left[\frac{\pi}{N'}\left(m+\frac12+\frac{N'}2\right)
\left(j+\frac12\right)\right],\qquad 0\le m<2N'.
$$

The shorter of two adjacent blocks determines the overlap width. The falling and rising edges of the Kaiser–Bessel derived (KBD) windows are centered on the overlap. The decoder emits the overlap-add result and retains the unwindowed right half of the current block. Time samples are divided by $32768$ before analysis.

### 2.3 Core Sample Rate and QMF Analysis

Let $L_c$ be the active line count and $k_x$ the first high band for A-SPX. SIMPLE uses $k_x=64$. Set $L=\max(L_c,32k_x)$. To avoid repeated rate changes, the [analyzer](../src/transforms.cpp) uses [two sets of thresholds](../src/qmf_tables.h) to bound the permitted range. A bracketed condition evaluates to 1 when true and 0 otherwise.

$$
\begin{aligned}
M_{\max}&=64-16\sum_{a\in\{1280,864,416\}}[L\le a],\\
M_{\min}&=64-16\sum_{a\in\{1536,1024,512\}}[L<a].
\end{aligned}
$$

The first frame uses $M_{\max}$. If $M<M_{\min}$, the rate rises immediately to $M_{\min}$. For a decrease, the decoder records the lower candidate and counts 2,048 samples for each subsequent frame that retains it. The rate changes once the count exceeds 2,976. Interpolating the overlap, analysis history and delay queue at the new sample centers preserves 32 slots per frame.

Append $w[640]=0$ to the 640-point prototype and interpolate linearly at $64\ell/M$ to obtain $w_M[\ell]$. Let $x_t[\ell]$ hold the latest $10M$ samples in reverse order, starting at the end of slot $t$. Fold the windowed history down to $2M$ points and apply complex modulation.

$$
u_t[r]=\sum_{a=0}^{4}w_M[r+2Ma]\,x_t[r+2Ma],\qquad 0\le r<2M,
$$

$$
Q[t,k]=\frac{64}{M}\sum_{r=0}^{2M-1}u_t[r]\,
\exp\!\left[\mathrm{i}\pi\left(k+\frac12\right)
\left(\frac{r+1/2}{M}-\frac1{64}\right)\right],\qquad 0\le k<M.
$$

The remaining bands start at zero. At $M=64$ the phase reduces to $\pi(k+1/2)(2r-1)/128$. This convention determines the direction of rotation when copying bands in the next section.

---

## 3. Companding and A-SPX High-Frequency Reconstruction

### 3.1 Low-Band Level and Gain

[Companding](../src/extension.cpp) acts on the low bands covered by the envelope. Let $\phi_k=-\exp[-\mathrm{i}\pi(k+1/2)/128]$. After removing the carrier phase, let $a_k,b_k$ be the absolute values of the real and imaginary parts of $Q_i[t,k]\overline{\phi_k}$. The level and gain for one channel in each slot are

$$
L_i[t]=\frac{0.9105}{k_x}\sum_{k=0}^{k_x-1}
\left(\max(a_k,b_k)+\tfrac12\min(a_k,b_k)\right),
\qquad
G_i[t]=2^{20/13}L_i[t]^{7/13}.
$$

Synchronous mode requires common time boundaries and applies $(G_L+G_R)/2$ to both channels. When interval averaging is requested, independent mode averages $L_i$ before exponentiation. Synchronous mode averages the shared gain over time. The exponent $7/13$ makes the order significant. With companding and averaging disabled, the samples pass through unchanged.

### 3.2 Second-Order Prediction and Band Patching

[A-SPX](../src/extension.cpp) multiplies the aligned source samples by $32768$ to put $P_p[t]$ on the scale used by the envelope powers. Here $t$ is local to a frame. The predictor uses 4 slots from the preceding frame, 32 current slots and 6 slots of lookahead. For source band $p$, it solves a complex least-squares problem over 19 even slots.

$$
\min_{\alpha_0,\alpha_1}
\sum_{j=0}^{18}\left|
P_p[2j]+\alpha_0 P_p[2j-2]+\alpha_1 P_p[2j-4]
\right|^2.
$$

Let $\mathbf x_1,\mathbf x_2$ be the columns at lags 2 and 4. The implementation takes the target and $\mathbf x_2$ and subtracts their respective projections onto $\mathbf x_1$. It sets $\alpha_1=0$ when the residual of the second column satisfies the following bound, with $\varepsilon$ the machine epsilon for double precision. This avoids subtracting nearly equal products of covariances for tonal inputs.

$$
\lVert\mathbf x_{2,\perp}\rVert^2\le
(19\varepsilon)^2\max\!\left(\lVert\mathbf x_1\rVert^2,\lVert\mathbf x_2\rVert^2\right).
$$

If the first column has zero energy, $\alpha_0=0$. A magnitude of 4 or more for either coefficient clears both. With $\gamma$ denoting the smoothed bandwidth expansion factor of the current noise band, the patch from $p$ to $k$ is

$$
V_k[t]=\frac{\phi_k}{4\phi_p}
\left(P_p[t]+\gamma\alpha_0P_p[t-2]
+\gamma^2\alpha_1P_p[t-4]\right).
$$

Within a patch, $k-p$ is constant, so the phase ratio $\phi_k/\phi_p$ can be computed once. Slots 28 through 31 become the next frame’s history. The six lookahead slots belong to that next frame.

### 3.3 Envelope Power and Stereo Balance

With 1.5 dB steps, reconstructed signal indices range from $-24$ to $70$ and balance indices from $-24$ to $48$. With 3 dB steps the ranges are $[-12,35]$ and $[-12,24]$. Noise indices range from $0$ to $29$ and noise balance indices from $0$ to $24$. The decoder doubles balance deltas before accumulation. All ranges include both endpoints.

The [envelope decoder](../src/envelopes.cpp) retains differential history in the quantized domain. Independent coding gives a target signal power $S=64\cdot2^{q_s/a}$ and noise ratio $R=2^{6-q_n}$, where $a$ is 1 or 2 according to the signal quantization mode. Balance coding treats the first channel’s value as the mean of the two channels. With $p_b=2^{q_b/a-12}$, the channel powers are

$$
S_L=\frac{2S p_b}{1+p_b},\qquad S_R=\frac{2S}{1+p_b},
\qquad S_L+S_R=2S.
$$

The same split applies to the noise ratio with the balance exponent changed to $q_b-12$. For an envelope covering slots $[t_0,t_1)$, the estimated patch power is

$$
E_k=\frac{1}{t_1-t_0}\sum_{t=t_0}^{t_1-1}\lvert V_k[t]\rvert^2.
$$

With frequency interpolation disabled, each band in the group uses the group mean of $E_k$. The time denominator counts actual QMF slots.

### 3.4 Gain Limiting and Energy Compensation

Split the target power into $T_k=S_k/(1+R_k)$ and $N_k=T_kR_k$. Let $h_k$ indicate an active harmonic anywhere in the signal band group and $a_t$ indicate an attack envelope. The sine power $P_k$ equals $T_k$ at a harmonic center and zero elsewhere. The initial power gain of the copied signal is

$$
g_k=\frac{1}{1+E_k}
\begin{cases}
N_k & h_k=1,\\
S_k & h_k=0,\ a_t=1,\\
T_k & h_k=0,\ a_t=0.
\end{cases}
$$

The constant 1 in the denominator makes the balance between copied and added components sensitive to the $1/4$ amplitude factor in the patch. Each limiter group $\mathcal G$ shares a ceiling, with $m=1$ when limiting is enabled and $m=2^{15}$ otherwise.

$$
C=\min\!\left(2^{33},\,1.41254^2m
\frac{\sum_{k\in\mathcal G} S_k}{\sum_{k\in\mathcal G} E_k}\right),
\qquad \bar g_k=\min(g_k,C).
$$

When the sum of estimated powers is zero, $C=2^{33}$. If $g_k>C$, scale the noise power by $C/g_k$ as well. Noise injection is disabled during attacks and at harmonic centers. Let $\bar N_k$ be the adjusted noise power. The group power compensation factor is

$$
B=\min\!\left(1.584893192^2,\,
\frac{\sum_{k\in\mathcal G} S_k}
{0.5+\sum_{k\in\mathcal G}(E_k\bar g_k+\bar N_k+P_k)}\right).
$$

Let $\eta_{t,k}$ be a complex sample from the [noise table](../src/aspx_tables.h) and $\sigma_{t,k}$ the four-phase sine sequence, conjugated for odd bands. Each power gain is converted to an amplitude gain by taking its square root. Noise and sine components also receive the target carrier phase.

$$
\widehat X[t,k]=\frac{
\sqrt{B\bar g_k}\,V_k[t]+
\phi_k\left(\sqrt{B\bar N_k}\,\eta_{t,k}+\sqrt{BP_k}\,\sigma_{t,k}\right)
}{32768}.
$$

The FIC flag controls whether the original subband is added before the harmonic onset boundary. TIC flags select pairs of slots in which the original signal is retained across all bands. Envelope tails crossing the frame boundary are merged in the next frame. The resulting $X_i[t,k]$ feeds stereo synthesis or IMS rendering. These subband power constraints leave PCM peaks unrestricted.

### 3.5 Local Recovery from Out-of-Range Envelopes

Each coded channel keeps separate differential references for signal and noise. An independent frame starts without prior references. An out-of-range index invalidates its row and all subsequent time-differential (DT) rows that depend on it. The decoder still reads every codeword. A valid frequency-differential (DF) row restores the corresponding reference, even within the same frame. Truncation, invalid codewords and invalid envelope borders still cause decoding to fail.

Signal envelope $i$ uses the noise row $j(i)$ that covers it. Both rows must be valid for high-frequency reconstruction. Independently coded channels are evaluated separately. In balance mode both outputs depend on the level and balance rows for both signal and noise. Losing any of these rows disables extension for both channels over the affected interval. Reference validity stays separate for each coded channel across mode changes.

Affected slots retain the core subbands. Low-band companding, predictor history and IMS spatial updates continue normally. Skipping $L$ slots with $K$ extension bands per slot advances the noise index by $LK\bmod512$ and the sine phase by $L\bmod4$. Only valid tail slots carry their extension into the next frame. [Seek checkpoints](../src/decoder.cpp) preserve the differential references, pending envelopes and tail state together.

---

## 4. IMS Spatial Parameters and the Two-Input, Three-Output Matrix

### 4.1 Parameter Groups and Differential Coding

The [IMS parameter parser](../src/renderer.cpp) supports mode 0 updates spanning one or two frames without extra gain. Every update carries a main matrix. The room send and ratio share a presence flag and frequency grid, with separate scale bits.

| Group | Row | Contents |
|---|---|---|
| Main matrix $A$ | $2i+e$ | Left to left, left to right, right to left, right to right |
| Send matrix $B$ | $i$ | Real coefficients from the left and right inputs to a shared room send |
| Ratio $r$ | 0 | One scalar per band controlling normalization of both paths |

The decoder reads [Huffman symbols](../src/bitstream/ims_huffman_tables.h) in row, parameter band, tap and real/imaginary component order. The first update must be independent. Frequency prediction starts with an absolute index at each row boundary and whenever the tap or component count changes. Time prediction requires the same grid and scale for that group in the preceding update. The decoder accumulates differences before inverse quantization.

### 4.2 Band Expansion and Normalization

The [parameter tables](../src/ims_tables.h) store the last QMF band included in each parameter band. Given upper bounds $u_b$, the band index is $b(k)=\min\{b\mid k\le u_b\}$. All three groups expand to the 19-band grid with zeros for missing taps and imaginary parts.

| Band count | Inclusive QMF upper bounds |
|---:|---|
| 19 | 0, 1, 2, 3, 4, 5, 6, 8, 10, 13, 16, 19, 22, 26, 30, 35, 40, 46, 63 |
| 13 | 0, 1, 3, 6, 10, 16, 19, 22, 26, 30, 35, 40, 63 |
| 8 | 0, 1, 3, 6, 16, 22, 30, 63 |

For the 19-band main matrix, QMF bands 0–2 each use two complex taps, bands 3–6 each use one complex tap and the other parameter bands each use one real tap. This gives $3\times4+4\times2+12=32$ scalars per row. The send matrix has only real taps, giving $3\times2+16=22$ scalars per row on the same grid.

Let $s\in\{0,1\}$ be the scale bit of the group being decoded and $d=10/2^s$. Real and imaginary matrix components each use $D_s$. The ratio index $q_r$ uses an exponential map.

$$
x=\frac{q-10d}{d},\qquad D_s(q)=x|x|^{1/4},\qquad
r=2^{q_r/(3-s)-5}.
$$

Taps $\ell=0,1$ refer to the current and preceding slots. With $\rho=0.013389338739216328$, the inverse-quantized main matrix $A$, send matrix $B$ and ratio $r$ give the following targets in each band.

$$
\begin{aligned}
N_b&=(1+\rho r_b^2)^{-1/2},\\
H^{\mathrm{tar}}_{ie,b,\ell}&=N_b A_{ie,b,\ell},\\
U^{\mathrm{tar}}_{i,b,\ell}&=N_b\max(1,r_b)B_{i,b,\ell}.
\end{aligned}
$$

For example, if every group uses $s=0$, then $D_0(100)=0$ and $D_0(110)=1$. A ratio index $q_r=15$ gives $r=1$, so both paths receive the factor $1/\sqrt{1+\rho}$. An update carrying only the main matrix sets $r=0$ and $U^{\mathrm{tar}}=0$. The send fades to zero while energy already in the room continues to decay.

### 4.3 Slot-by-Slot Interpolation and Mixing

At startup, the current-slot taps of the main matrix form the identity. Other taps and the input history start at zero. The [renderer](../src/renderer.cpp) holds each new update for one frame to align it with the audio. A span of $s_f\in\{1,2\}$ frames gives a transition of $T=32s_f$ slots. For any component $C$, the renderer computes the step once and adds it before mixing each slot.

$$
\Delta C=\frac{C^{\mathrm{tar}}-C_0}{T},
\qquad C_j=C_{j-1}+\Delta C,\qquad 1\le j\le T.
$$

Ignoring rounding, $C_j=C_0+j\Delta C$. A one-frame update reaches its target on slot 32, whereas a two-frame update reaches its midpoint there. The renderer preserves the stereo pair until the first update. If subsequent frames omit payload 18, it finishes the current ramp and holds the matrix coefficients until the next update.

Let $b=b(k)$ denote the expanded parameter band and $L_k=[k<3]$. Both the direct signal $D_e$ at each ear and the room send $S$ use the original pair of inputs.

$$
\begin{aligned}
D_e[t,k]&=\sum_{i=0}^1\sum_{\ell=0}^{L_k} H_{ie,b,\ell}[t]X_i[t-\ell,k],\\
S[t,k]&=\sum_{i=0}^1\sum_{\ell=0}^{L_k} U_{i,b,\ell}[t]X_i[t-\ell,k].
\end{aligned}
$$

Only the lowest three QMF bands need the previous input slot. An independent update removes the dependency on earlier quantized indices. The current matrix, input history and room feedback remain continuous.

---

## 5. From 64 QMF Bands to 77 Hybrid Bands

### 5.1 Low-Band Splitting and Modulation Direction

The [hybrid filter bank](../src/renderer.cpp) analyzes $D_L,D_R,S$ identically. It splits the lowest three QMF bands into 8, 4 and 4 subbands and retains the original resolution of the other 61, giving $8+4+4+61=77$ bands. The 13-tap symmetric prototypes $w_K$ appear in [ETSI TS 126 405 V6.0.0, clause 5.2.2, Table 1](https://www.etsi.org/deliver/etsi_ts/126400_126499/126405/06.00.00_60/ts_126405v060000p.pdf#page=8).

Let $K$ be the split count of parent band $k$. Frequencies are measured in units of $1/16$ cycle per slot. Sort the 16 subbands by increasing absolute value of the original frequency $\nu_{k,j}$. Break ties by preferring positive frequencies, then by parent band index.

$$
\nu_{k,j}=4(2k+1)-8+\frac{16}{K}\left(j+\frac12\right),
\qquad 0\le j<K.
$$

Write $\nu_h$ for the sorted frequencies. The implementation wraps $\lvert\nu_h\rvert$ into $[-8,8)$ with period 16 to obtain the modulation index $m_h$. For the two originally negative frequencies, $h=1,3$, the operator $J_h$ conjugates the sample before analysis and again at recombination. On all other bands $J_h$ is the identity.

| $h$ | Parent band $k_h$ | Modulation index $m_h$ |
|---|---|---|
| 0–7 | 0, 0, 0, 0, 0, 1, 0, 0 | 1, 1, 3, 3, 5, 6, 7, −7 |
| 8–15 | 1, 0, 1, 2, 1, 2, 2, 2 | −6, −5, −2, −2, 2, 2, 6, −6 |

For example, $h=1$ has original frequency $-1$ and uses $m_1=1$. The two conjugations reverse the modulation direction. Band $h=7$ starts at $9$ and wraps to $m_7=-7$ without conjugation. These indices correspond to [`source`, `hybrid_bin` and `conjugate`](../src/ims_tables.h).

### 5.2 Recombination and the Six-Slot Delay

For any input $Z$, low-band analysis gives

$$
V_h[t]=\sum_{n=0}^{12} w_K[n]\,
\exp\!\left(\mathrm{i}\pi m_h\frac{n-6}{8}\right)
J_h\!\left(Z[t-n,k_h]\right).
$$

Write $Y_h$ for the signal after room processing. The parent band is reconstructed as $Z'[t,k]=\sum_{h:k_h=k}J_h(Y_h[t])$. For $Y_h=V_h$, the two conjugations restore the original modulation directions. Adjacent angular frequencies within one parent are spaced by $2\pi/K$, so the branch sum contains the factor

$$
\sum_{j=0}^{K-1}\exp\!\left(\mathrm{i}\frac{2\pi j(n-6)}{K}\right)
=\begin{cases}
K & K\mid(n-6),\\
0 & K\nmid(n-6).
\end{cases}
$$

For $K=8$ only the center tap survives. For $K=4$ the two other candidates $w_4[2]$ and $w_4[10]$ vanish. Both windows satisfy $w_K[6]=1/K$, so an unmodified signal gives $Z'[t,k]=Z[t-6,k]$. For $16\le h<77$, setting $V_h[t]=Z[t-6,h-13]$ directly aligns all bands.

---

## 6. The pHRTF Room Model and Binaural Return

The [profile reader](../src/room.cpp) checks the layout, checksum and sample rate. Table A provides all-pass gains, delays, complex damping factors and weights for the two ears. Each Q15 component is a signed integer divided by $32768$. The reader checks the sample rate in Table B. Its directional responses do not enter the direct mix in Section 4.

### 6.1 Three-Stage All-Pass Diffusion

The 64 room filters operate on hybrid indices $0\le h<64$. The other 13 bands correspond to QMF bands 51–63 and carry only direct sound. Suppress the index $h$ for now. The hybrid room send $V_S[t]/\sqrt2$ passes through three all-pass stages in series with delays $d$ of 1, 2 and 3 slots. For a stage with input $x$, gain $a$ and state $z_d$, the recursion is

$$
z_d[t]=x[t]-a z_d[t-d],\qquad y[t]=a z_d[t]+z_d[t-d].
$$

Eliminating the state gives the transfer function below. A real gain $a$ with $|a|<1$ yields a stable filter. On the unit circle the numerator and denominator have equal squared magnitudes, so each stage redistributes energy in time through its phase response while retaining unit magnitude.

$$
H_d(z)=\frac{a+z^{-d}}{1+az^{-d}},\qquad
\lvert a+e^{-\mathrm i d\omega}\rvert^2
=\lvert1+ae^{-\mathrm i d\omega}\rvert^2
=1+a^2+2a\cos(d\omega).
$$

### 6.2 Four-Line Feedback Delay Network

Let $u[t]$ be the output of the final all-pass stage and $\mathbf v[t]$ the four values written to the feedback lines. The delays are $(d_0,d_1,d_2,d_3)=(25,23,17,8)$ slots. Each line reads $l_j[t]=v_j[t-d_j]$. A normalized Hadamard matrix mixes the four values. The network adds the common input and applies the complex damping factor $F_j$ of each line.

$$
\mathbf M=\frac12
\begin{bmatrix}
1&1&1&1\\
1&-1&1&-1\\
1&1&-1&-1\\
1&-1&-1&1
\end{bmatrix},
\qquad
\mathbf v[t]=\operatorname{diag}(F_0,\ldots,F_3)
\left(u[t]\mathbf 1+\mathbf M\mathbf l[t]\right).
$$

The relation $\mathbf M^\mathsf T\mathbf M=I$ makes the mixing stage energy preserving. To account for all samples stored in the unequal delay lines, define

$$
\mathcal E[t]=\sum_{j=0}^3\sum_{a=0}^{d_j-1}|v_j[t-a]|^2,
\qquad \beta=\max_j |F_j|<1.
$$

When $u[t]=0$, each line gains one new value and releases one old value per slot. It follows that

$$
\begin{aligned}
\mathcal E[t]-\mathcal E[t-1]
&=\lVert\mathbf v[t]\rVert^2-\lVert\mathbf l[t]\rVert^2\\
&\le -(1-\beta^2)\lVert\mathbf l[t]\rVert^2.
\end{aligned}
$$

Feedback energy decays as samples leave the lines. The bound gives no fixed slot count after which the tail is exactly zero. Sample-accurate seeking therefore has to restore the room state.

### 6.3 Return to Each Ear

Let $d_r\in\{1,\ldots,25\}$ be the common return delay, $G_{j,h}$ a real gain and $W_{e,j,h}$ a complex ear weight. The return reads values written $d_r$ slots earlier, weights them for each ear and adds them to the direct signal.

$$
Y_{e,h}[t]=V_{D_e,h}[t]+
\sum_{j=0}^3 W_{e,j,h}G_{j,h}v_{j,h}[t-d_r],\qquad 0\le h<64.
$$

For $64\le h<77$, set $Y_{e,h}=V_{D_e,h}$. Recombination as described in Section 5 restores 64 QMF bands per ear. The output preserves $d_r$ as the delay of the room response relative to the direct sound. If the profile declares extra taps, their coefficients and mixing matrix must be zero.

---

## 7. PCM Synthesis and Sample Alignment

### 7.1 QMF Synthesis

Stereo synthesis takes $X_i[t,k]$ directly. Binaural synthesis uses the recombined bands from Section 6. Write $Z[t,k]$ for the input to either output channel. The [QMF synthesizer](../src/transforms.cpp) computes 128 real values per slot and overlap-adds the latest ten slots with the prototype from Section 2.

$$
P_t[r]=\Re\left\{\frac1{64}\sum_{k=0}^{63}Z[t,k]
\exp\!\left[\frac{\mathrm{i}\pi}{128}\left(k+\frac12\right)(2r-255)\right]\right\},
\qquad 0\le r<128,
$$

$$
y[64t+p]=\sum_{a=0}^9 w[64a+p]\,P_{t-a}[p+64(a\bmod 2)],\qquad 0\le p<64.
$$

With `--bands N`, the [decoder](../src/decoder.cpp) zeros bands $k\ge N$ before stereo synthesis and IMS mixing, then again before binaural synthesis. Each slot still produces 64 samples.

### 7.2 Audio and Control Timing

The [alignment stage](../src/extension.cpp) delays the control data by one frame. At 48 kHz, the transform block contributes a center offset of $2048/2$ samples and the QMF analysis history contributes $(640-64)/2$. The additional audio delay required to meet the delayed controls is

$$
D_{\mathrm{st}}=2048-\frac{2048}{2}-\frac{640-64}{2}
=736=352+6\times64.
$$

The core delay queue contributes 352 samples. Six slots provide lookahead and continuity across A-SPX frames. SIMPLE follows the same clock. The hybrid bank in Section 5 adds $6\times64=384$ samples to the binaural path.

| Output mode | Additional stereo delay | Additional binaural delay | Common trim $D$ |
|---|---:|---:|---:|
| Stereo | 0 | — | 736 |
| Binaural | — | 384 | 1120 |
| Paired `Output::paired` | 384 | 384 | 1120 |

Paired output carries the last 384 stereo samples of one frame into the next. Both pairs in a `PcmView` then cover exactly the same interval. A player can switch signals without moving its read cursor.

### 7.3 Presentation Interval and Draining

Let $[n_0,n_1)$ be the interval selected by the container edits, with $n_0,n_1$ measured in samples per channel. When decoding a prefix of $F$ coded frames, first set $n_1\leftarrow\min(n_1,2048F)$. An empty interval is an error. The [file reader](../src/media.cpp) retains the coded packets before $n_0$ to reconstruct history and selects the following samples from the causal output $y$.

$$
y_{\mathrm{file}}[s]=y[n_0+D+s],\qquad 0\le s<n_1-n_0.
$$

If the interval extends past the last regular block, one call to `drain_view()` retrieves $D$ samples from the remaining overlap and delay buffers for the same trim. The file contains exactly $n_1-n_0$ samples per channel. Room decay does not extend its duration.

### 7.4 Output Gain, Sample Peaks and Integer Conversion

The [CLI output stage](../src/pcm_output.cpp) applies the gain $g$ specified by `--gain-db` (default 0 dB) to the trimmed double-precision PCM before conversion to single precision. For each stereo pair, define

$$
x_c[s]=\operatorname{float32}\bigl(y_{\mathrm{file},c}[s]\,10^{g/20}\bigr),\qquad
p_s=\max_{c\in\{L,R\}}|x_c[s]|,\qquad P=\max_s p_s.
$$

`peak` is $P$ and `peak level` is $20\log_{10}P$ dBFS, with silence at $-\infty$ dBFS. The number of sample frames above full scale is $\sum_s [p_s>1]$. The meter uses the actual samples without oversampling. Gain and metering leave the decoder history unchanged.

Int24 output clamps $x$ to $[-1,1]$, multiplies by $2^{23}-1$ in single precision, truncates toward zero and writes the low 24 bits in little-endian order without dither. The two full-scale values map to $8388607$ and $-8388607$. Overloads are written as full-scale integers only when the user permits clipping.

---

## 8. Sample-Accurate Seeking and Sequential Decoding

### 8.1 From Playback Position to Decoder Block

[`FileDecoder::seek`](../src/media.cpp) updates only the cursor. For playback position $s$, the next `read()` adds the container start and compensation to find the target block $f_s$ and offset $p_s$ in the causal output.

$$
m=n_0+D+s,\qquad
f_s=\left\lfloor\frac{m}{2048}\right\rfloor,\qquad
p_s=m-2048f_s.
$$

For example, seeking to one second in a track with $n_0=0$ gives $s=48000$. Both output modes start in block 23, but their first reads have different lengths.

| Output mode | $m$ | $f_s$ | $p_s$ | Samples remaining in block |
|---|---:|---:|---:|---:|
| Stereo | 48736 | 23 | 1632 | 416 |
| Binaural or paired | 49120 | 23 | 2016 | 32 |

A seek within the current synthesized block reuses its samples. A seek into the drain block respects its actual length. The position $s=n_1-n_0$ is valid and returns an empty view on the next read.

### 8.2 Checkpoints and State Restoration

The feedback network in Section 6 retains the influence of earlier inputs. Resetting a fixed number of frames before the target cannot guarantee sample equality with sequential playback. The [file decoder](../src/media.cpp) stores [decoder state](../src/decoder.cpp) at frame boundaries and resumes at the nearest available position at or before the target. It can use its current progress, a saved checkpoint or the beginning of the file.

| Stage | History needed for restoration |
|---|---|
| IMDCT and QMF | Unwindowed right half, core rate and switching counters, analysis history, delay queue and synthesis history |
| A-SPX | Differential indices, delayed controls, low-band history, lookahead, envelope tails, noise and sine phases |
| IMS | Parameter predictors, pending update, current matrix, interpolation steps and slots left, previous inputs for the lowest three bands |
| Room and paired alignment | Hybrid history, all-pass states, feedback lines, ring positions and the final 384 stereo samples |

Let $P$ be `FileOptions::seek_points`, which defaults to 96. For $P>0$, the last output block index $f_{\max}$ and checkpoint spacing $J$ in coded frames are

$$
f_{\max}=\left\lfloor\frac{n_1+D-1}{2048}\right\rfloor,
\qquad
J=\max\!\left(64,\left\lfloor
\frac{f_{\max}}{1+\min(f_{\max},P)}
\right\rfloor+1\right).
$$

The decoder saves the state immediately before frames $J,2J,\ldots$ only as it reaches them. The first seek into an unread region still requires decoding forward from a known state. Setting $P=0$ disables checkpoints. Sequential decoding through `decode_file`, `decode_input` or the CLI never builds a checkpoint cache.

### 8.3 Work That Can Be Skipped During Pre-Roll

Pre-roll still advances the spectrum, QMF analysis, A-SPX, IMS mix and room feedback for every frame. Intermediate frames whose samples will be discarded can skip QMF synthesis. As Section 7 shows, synthesis uses only the latest 10 slots, and one frame contains 32. Fully synthesizing the frame immediately before a target or checkpoint replaces all 10 slots and supplies the correct final 6 slots of PCM for paired alignment.

The [player regression tests](../tests/media_tests.cpp) use [synthetic frames](../tests/fixtures.h) to check seeks across checkpoints, end trimming, band limits and disabled caching. [`seek_check`](../tests/seek_check.cpp) uses a separate instance for a sequential decode and keeps only the reference windows around the selected positions. For the same input, settings and build, it compares double-precision PCM after each seek with the reference bytes. The [README](../README.en.md#verifying-seeks) shows how to run it.
