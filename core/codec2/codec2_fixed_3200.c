// SPDX-License-Identifier: LGPL-2.1-only
// Fixed-point Codec 2 3200 encoder for MCUs without an FPU.
// Derived from the Codec 2 analysis, LPC/LSP conversion and scalar quantizers.
// The bitstream is standard Codec 2 3200; the analysis is intentionally not bit-exact.
#include "codec2_fixed_3200.h"

#include <string.h>

#include "quantise.h"

#define Q 20
#define ONE (1 << Q)
#define N 320
#define NW 279
#define WSTART (N / 2 - NW / 2)
#define LPC 10

static const uint16_t hann_q15[279] = {
  0, 4, 17, 38, 67, 105, 150, 205, 267, 338, 417, 504,
  599, 702, 813, 933, 1060, 1195, 1337, 1488, 1646, 1811, 1984, 2164,
  2352, 2547, 2748, 2957, 3173, 3395, 3624, 3860, 4102, 4350, 4604, 4864,
  5131, 5403, 5680, 5963, 6252, 6545, 6844, 7147, 7455, 7768, 8085, 8407,
  8732, 9062, 9395, 9731, 10071, 10415, 10761, 11110, 11462, 11817, 12173, 12532,
  12893, 13256, 13620, 13986, 14353, 14721, 15089, 15459, 15829, 16199, 16569, 16939,
  17309, 17679, 18047, 18415, 18782, 19148, 19512, 19875, 20236, 20595, 20951, 21306,
  21658, 22007, 22353, 22697, 23037, 23373, 23706, 24036, 24361, 24683, 25000, 25313,
  25621, 25924, 26223, 26516, 26805, 27088, 27365, 27637, 27904, 28164, 28418, 28666,
  28908, 29144, 29373, 29595, 29811, 30020, 30221, 30416, 30604, 30784, 30957, 31122,
  31280, 31431, 31573, 31708, 31835, 31955, 32066, 32169, 32264, 32351, 32430, 32501,
  32563, 32618, 32663, 32701, 32730, 32751, 32764, 32768, 32764, 32751, 32730, 32701,
  32663, 32618, 32563, 32501, 32430, 32351, 32264, 32169, 32066, 31955, 31835, 31708,
  31573, 31431, 31280, 31122, 30957, 30784, 30604, 30416, 30221, 30020, 29811, 29595,
  29373, 29144, 28908, 28666, 28418, 28164, 27904, 27637, 27365, 27088, 26805, 26516,
  26223, 25924, 25621, 25313, 25000, 24683, 24361, 24036, 23706, 23373, 23037, 22697,
  22353, 22007, 21658, 21306, 20951, 20595, 20236, 19875, 19512, 19148, 18782, 18415,
  18047, 17679, 17309, 16939, 16569, 16199, 15829, 15459, 15089, 14721, 14353, 13986,
  13620, 13256, 12893, 12532, 12173, 11817, 11462, 11110, 10761, 10415, 10071, 9731,
  9395, 9062, 8732, 8407, 8085, 7768, 7455, 7147, 6844, 6545, 6252, 5963,
  5680, 5403, 5131, 4864, 4604, 4350, 4102, 3860, 3624, 3395, 3173, 2957,
  2748, 2547, 2352, 2164, 1984, 1811, 1646, 1488, 1337, 1195, 1060, 933,
  813, 702, 599, 504, 417, 338, 267, 205, 150, 105, 67, 38,
  17, 4, 0
};

static const uint16_t acos_hz[257] = {
  0, 159, 225, 276, 319, 357, 391, 423, 453, 480, 507, 532,
  556, 579, 601, 623, 643, 664, 683, 703, 721, 740, 758, 775,
  792, 809, 826, 842, 858, 874, 890, 905, 920, 935, 950, 964,
  979, 993, 1007, 1021, 1035, 1048, 1062, 1075, 1089, 1102, 1115, 1128,
  1140, 1153, 1166, 1178, 1191, 1203, 1215, 1227, 1239, 1251, 1263, 1275,
  1287, 1299, 1310, 1322, 1333, 1345, 1356, 1368, 1379, 1390, 1401, 1412,
  1423, 1434, 1445, 1456, 1467, 1478, 1489, 1500, 1511, 1521, 1532, 1543,
  1553, 1564, 1574, 1585, 1595, 1606, 1616, 1627, 1637, 1647, 1658, 1668,
  1678, 1689, 1699, 1709, 1719, 1729, 1740, 1750, 1760, 1770, 1780, 1790,
  1800, 1810, 1820, 1830, 1840, 1850, 1860, 1870, 1880, 1890, 1900, 1910,
  1920, 1930, 1940, 1950, 1960, 1970, 1980, 1990, 2000, 2010, 2020, 2030,
  2040, 2050, 2060, 2070, 2080, 2090, 2100, 2110, 2120, 2130, 2140, 2150,
  2160, 2170, 2180, 2190, 2200, 2210, 2220, 2230, 2240, 2250, 2260, 2271,
  2281, 2291, 2301, 2311, 2322, 2332, 2342, 2353, 2363, 2373, 2384, 2394,
  2405, 2415, 2426, 2436, 2447, 2457, 2468, 2479, 2489, 2500, 2511, 2522,
  2533, 2544, 2555, 2566, 2577, 2588, 2599, 2610, 2621, 2632, 2644, 2655,
  2667, 2678, 2690, 2701, 2713, 2725, 2737, 2749, 2761, 2773, 2785, 2797,
  2809, 2822, 2834, 2847, 2860, 2872, 2885, 2898, 2911, 2925, 2938, 2952,
  2965, 2979, 2993, 3007, 3021, 3036, 3050, 3065, 3080, 3095, 3110, 3126,
  3142, 3158, 3174, 3191, 3208, 3225, 3242, 3260, 3279, 3297, 3317, 3336,
  3357, 3377, 3399, 3421, 3444, 3468, 3493, 3520, 3547, 3577, 3609, 3643,
  3681, 3724, 3775, 3841, 4000
};

static const uint16_t log2_frac[256] = {
  0, 369, 736, 1102, 1466, 1829, 2190, 2551, 2909, 3267, 3623, 3978,
  4331, 4683, 5034, 5384, 5732, 6079, 6425, 6769, 7112, 7454, 7795, 8134,
  8473, 8810, 9146, 9480, 9814, 10146, 10477, 10807, 11136, 11464, 11791, 12116,
  12440, 12764, 13086, 13407, 13727, 14046, 14363, 14680, 14996, 15310, 15624, 15937,
  16248, 16559, 16868, 17177, 17484, 17791, 18096, 18401, 18704, 19007, 19308, 19609,
  19909, 20207, 20505, 20802, 21098, 21393, 21687, 21980, 22272, 22564, 22854, 23144,
  23433, 23720, 24007, 24293, 24579, 24863, 25146, 25429, 25711, 25992, 26272, 26551,
  26830, 27108, 27384, 27660, 27936, 28210, 28484, 28757, 29029, 29300, 29571, 29840,
  30109, 30378, 30645, 30912, 31178, 31443, 31707, 31971, 32234, 32496, 32758, 33019,
  33279, 33538, 33797, 34055, 34312, 34569, 34825, 35080, 35334, 35588, 35841, 36094,
  36346, 36597, 36847, 37097, 37346, 37595, 37842, 38090, 38336, 38582, 38827, 39072,
  39316, 39559, 39802, 40044, 40286, 40527, 40767, 41006, 41246, 41484, 41722, 41959,
  42196, 42432, 42667, 42902, 43137, 43370, 43603, 43836, 44068, 44300, 44530, 44761,
  44990, 45220, 45448, 45676, 45904, 46131, 46357, 46583, 46809, 47034, 47258, 47482,
  47705, 47928, 48150, 48372, 48593, 48813, 49034, 49253, 49472, 49691, 49909, 50127,
  50344, 50560, 50776, 50992, 51207, 51422, 51636, 51850, 52063, 52276, 52488, 52700,
  52911, 53122, 53332, 53542, 53751, 53960, 54169, 54377, 54584, 54791, 54998, 55204,
  55410, 55615, 55820, 56025, 56229, 56432, 56635, 56838, 57040, 57242, 57443, 57644,
  57845, 58045, 58245, 58444, 58643, 58841, 59039, 59237, 59434, 59631, 59827, 60023,
  60219, 60414, 60609, 60803, 60997, 61190, 61384, 61576, 61769, 61961, 62152, 62343,
  62534, 62725, 62915, 63104, 63294, 63483, 63671, 63859, 64047, 64234, 64421, 64608,
  64794, 64980, 65166, 65351
};

static const uint16_t fixed_lsp_cb[LPC][32] = {
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 250, 300, 350, 400, 450, 500, 550, 600, 650, 700, 750, 800, 850, 900, 950, 1000, 1050, 1100, 1150, 1200, 1250, 1300, 1350, 1400},
  {25, 50, 75, 100, 125, 150, 175, 200, 250, 300, 350, 400, 450, 500, 550, 600, 650, 700, 750, 800, 850, 900, 950, 1000, 1050, 1100, 1150, 1200, 1250, 1300, 1350, 1400},
  {25, 50, 75, 100, 125, 150, 175, 200, 250, 300, 350, 400, 450, 500, 550, 600, 650, 700, 750, 800, 850, 900, 950, 1000, 1050, 1100, 1150, 1200, 1250, 1300, 1350, 1400},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800},
  {25, 50, 75, 100, 125, 150, 175, 200, 225, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700, 725, 750, 775, 800}
};
static const int32_t bw_q[LPC + 1] = { 1048576, 1042285, 1036031, 1029815, 1023636, 1017494, 1011389, 1005321, 999289, 993293, 987333 };
static const uint64_t hann_power = 111937147848ull;


static int32_t mul(int32_t a, int32_t b)
{
	return (int32_t)(((int64_t)a * b) >> Q);
}

static int32_t div_q(int32_t a, int32_t b)
{
	return b != 0 ? (int32_t)(((int64_t)a * ONE) / b) : 0;
}

// log2 of a nonzero integer, Q16. The top eight mantissa bits select the table entry.
static int32_t log2_u64(uint64_t x)
{
	int msb = 0;
	uint64_t t = x;

	while (t >>= 1)
		msb++;
	uint8_t i = msb >= 8 ? (uint8_t)(x >> (msb - 8)) : (uint8_t)(x << (8 - msb));
	return msb * 65536 + log2_frac[i];
}

// 10*log10(x), Q16, from a log2(x) in the same format.
static int32_t db10(int32_t log2x)
{
	return (int32_t)(((int64_t)log2x * 197283 + 32768) >> 16);
}

static int energy_index(uint64_t raw, int32_t residual)
{
	if (raw == 0 || residual <= 0)
		return 0;
	// raw is sum((speech*hann_q15)^2)/2^30. hann_power is sum(hann_q15^2).
	// E = raw * residual * 2 / hann_power; residual is Q20 and is included as an integer here.
	int32_t loge = log2_u64(raw) + log2_u64((uint32_t)residual) - log2_u64(hann_power) + 65536;
	int32_t db = db10(loge);
	int32_t index = (int32_t)(((int64_t)(db + 10 * 65536) * 32 + 25 * 65536) / (50 * 65536));
	return index < 0 ? 0 : index > 31 ? 31 : index;
}

static int pitch_index(int period)
{
	if (period < 20)
		period = 20;
	if (period > 160)
		period = 160;
	// Wo=2*pi/p, linearly quantized between 2*pi/160 and 2*pi/20.
	int index = (128 * (160 - period) + (7 * period) / 2) / (7 * period);
	return index < 0 ? 0 : index > 127 ? 127 : index;
}

// Voicing of a 10 ms half: its normalized autocorrelation peak over the pitch lags. Dynamic scaling preserves quiet
// speech and keeps 80 products in 32 bits.
static int analyse_voicing(const int16_t *x)
{
	int32_t energy = 1;
	int best_score = 0;
	int peak = 0, shift = 0;

	for (int n = -160; n < 80; n++) {
		int a = x[n] < 0 ? -x[n] : x[n];
		if (a > peak) peak = a;
	}
	while ((peak >> shift) > 2047 && shift < 4) shift++;
	for (int n = 0; n < 80; n++) {
		int32_t v = x[n] >> shift;
		energy += v * v;
	}
	for (int p = 20; p <= 160; p++) {
		int32_t corr = 0, delayed = 0;
		for (int n = 0; n < 80; n++) {
			int32_t d = x[n - p] >> shift;
			corr += (x[n] >> shift) * d;
			delayed += d * d;
		}
		// 2*corr/(E+Edelayed) is bounded by one and does not favour level changes.
		int score = corr > 0 ? (int)(((int64_t)corr * 65536) / (energy + delayed)) : 0;
		if (score > best_score)
			best_score = score;
	}
	return energy > (128 << (2 * shift)) && best_score >= 18022; // about -5.2 dB normalized correlation
}

// Pitch period of the 20 ms block (sn[160..319], lags up to 160 into the history) by YIN's cumulative mean normalized
// difference r: the first minimum under 0.15, or with none the deepest; a minimum within 20 % of the previous period
// wins if it is no more than 0.15 above that. The autocorrelation peak this replaces favoured short lags (formants) and
// sent the pitch up an octave on vowels: a high-pitched voice. Samples are scaled to 10 bits so a difference fits 32 bits
static int analyse_pitch(const int16_t *sn, int previous)
{
	const int16_t *x = sn + 160;
	int32_t r[161];			// normalized difference, Q16
	int64_t cum = 0;
	int peak = 0, shift = 0;

	for (int n = 0; n < 320; n++) {
		int a = sn[n] < 0 ? -sn[n] : sn[n];
		if (a > peak) peak = a;
	}
	while ((peak >> shift) > 1023 && shift < 5) shift++;
	for (int p = 1; p <= 160; p++) {
		int32_t d = 0;
		for (int n = 0; n < 160; n++) {
			int32_t e = (x[n] >> shift) - (x[n - p] >> shift);
			d += e * e;
		}
		cum += d;
		r[p] = cum > 0 ? (int32_t)(((int64_t)d * p * 65536) / cum) : 65536;
	}
	int first = 0, deepest = 0, near = 0;
	for (int p = 21; p < 160; p++) {
		if (r[p] > r[p - 1] || r[p] > r[p + 1])
			continue;
		if (first == 0 && r[p] < 9830)	// 0.15
			first = p;
		if (deepest == 0 || r[p] < r[deepest])
			deepest = p;
		int dist = p > previous ? p - previous : previous - p;
		if (dist * 5 <= previous && (near == 0 || r[p] < r[near]))
			near = p;
	}
	int best = first ? first : deepest;
	if (best == 0)
		return previous;
	if (near && r[near] <= r[best] + 9830)
		best = near;
	return best;
}

static int32_t cheb(const int32_t *coef, int32_t x)
{
	int32_t t0 = ONE, t1 = x;
	int32_t sum = coef[5] + mul(coef[4], x);
	int32_t twox = 2 * x;

	for (int i = 2; i <= 5; i++) {
		int32_t t = mul(twox, t1) - t0;
		sum += mul(coef[5 - i], t);
		t0 = t1;
		t1 = t;
	}
	return sum;
}

static int lpc_to_lsp_hz(const int32_t *a, int *hz)
{
	int32_t p[LPC + 1] = { ONE }, q[LPC + 1] = { ONE };
	int roots = 0;

	for (int i = 1; i <= 5; i++) {
		p[i] = a[i] + a[LPC + 1 - i] - p[i - 1];
		q[i] = a[i] - a[LPC + 1 - i] + q[i - 1];
	}
	for (int i = 0; i < 5; i++) {
		p[i] *= 2;
		q[i] *= 2;
	}
	int32_t xl = ONE;
	const int32_t delta = ONE / 100;
	for (int j = 0; j < LPC; j++) {
		const int32_t *poly = (j & 1) ? q : p;
		int32_t left = cheb(poly, xl);
		int found = 0;
		int32_t xm = 0;
		while (xl >= -ONE) {
			int32_t xr = xl - delta;
			int32_t right = cheb(poly, xr);
			if ((right <= 0 && left >= 0) || (right >= 0 && left <= 0)) {
				for (int k = 0; k < 6; k++) {
					xm = (xl + xr) / 2;
					int32_t mid = cheb(poly, xm);
					if ((mid <= 0 && left >= 0) || (mid >= 0 && left <= 0))
						xr = xm;
					else {
						xl = xm;
						left = mid;
					}
				}
				xm = (xl + xr) / 2;
				xl = xm;
				found = 1;
				roots++;
				break;
			}
			xl = xr;
			left = right;
		}
		if (!found)
			break;
		// acos(x), in Hz, through a 256-interval interpolating table.
		uint32_t pos = (uint32_t)(((int64_t)(ONE - xm) * 256) >> 1);
		unsigned i = pos >> Q;
		if (i >= 256)
			hz[j] = 4000;
		else {
			uint32_t f = pos & (ONE - 1);
			hz[j] = (int)(acos_hz[i] + (((uint64_t)(acos_hz[i + 1] - acos_hz[i]) * f) >> Q));
		}
	}
	return roots;
}

static void analyse_lpc(const int16_t *history, int *hz, uint64_t *raw_out, int32_t *residual_out)
{
	int16_t w[N], x[N];
	uint64_t raw = 0;
	int peak = 0;

	memset(w, 0, sizeof w);
	for (int i = 0; i < NW; i++) {
		int32_t v = ((int32_t)history[WSTART + i] * hann_q15[i]) >> 15;
		w[WSTART + i] = (int16_t)v;
		raw += (uint32_t)(v * v);
		int a = v < 0 ? -v : v;
		if (a > peak)
			peak = a;
	}
	*raw_out = raw;
	if (raw == 0) {
		for (int i = 0; i < LPC; i++)
			hz[i] = i * 4000 / LPC;
		*residual_out = 0;
		return;
	}
	int shift = 0, p = peak;
	while (p > 2048) { p >>= 1; shift--; }
	while (p < 1024 && shift < 6) { p <<= 1; shift++; }
	for (int i = 0; i < N; i++)
		x[i] = shift >= 0 ? (int16_t)(w[i] << shift) : (int16_t)(w[i] >> -shift);

	int32_t r[LPC + 1] = { 0 }, rn[LPC + 1];
	for (int j = 0; j <= LPC; j++)
		for (int i = WSTART; i < WSTART + NW - j; i++)
			r[j] += (int32_t)x[i] * x[i + j];
	if (r[0] <= 0) {
		for (int i = 0; i < LPC; i++)
			hz[i] = i * 4000 / LPC;
		*residual_out = 0;
		return;
	}
	for (int i = 0; i <= LPC; i++)
		rn[i] = (int32_t)(((int64_t)r[i] * ONE) / r[0]);

	int32_t a[LPC + 1] = { ONE }, prev[LPC + 1] = { 0 };
	int32_t e = ONE;
	for (int i = 1; i <= LPC; i++) {
		int32_t sum = rn[i];
		for (int j = 1; j < i; j++)
			sum += mul(prev[j], rn[i - j]);
		int32_t k = e > 0 ? -div_q(sum, e) : 0;
		if (k > ONE || k < -ONE)
			k = 0;
		a[i] = k;
		for (int j = 1; j < i; j++)
			a[j] = prev[j] + mul(k, prev[i - j]);
		e = mul(e, ONE - mul(k, k));
		for (int j = 1; j <= i; j++)
			prev[j] = a[j];
	}
	for (int i = 1; i <= LPC; i++)
		a[i] = mul(a[i], bw_q[i]);
	*residual_out = e;
	if (lpc_to_lsp_hz(a, hz) != LPC)
		for (int i = 0; i < LPC; i++)
			hz[i] = i * 4000 / LPC;
}

void codec2_fixed_3200_init(struct CODEC2 *c2)
{
	for (int i = 0; i < N; i++)
		c2->fixed_sn[i] = 1;
	c2->fixed_pitch = 80;
}

void codec2_fixed_3200_encode(struct CODEC2 *c2, unsigned char *bits, short speech[])
{
	unsigned nbit = 0;
	int voiced[2], hz[LPC];
	uint64_t raw;
	int32_t residual;

	memmove(c2->fixed_sn, c2->fixed_sn + 160, 160 * sizeof(int16_t));
	memcpy(c2->fixed_sn + 160, speech, 160 * sizeof(int16_t));
	voiced[0] = analyse_voicing(c2->fixed_sn + 160);
	voiced[1] = analyse_voicing(c2->fixed_sn + 240);
	if (voiced[0] || voiced[1])
		c2->fixed_pitch = (int16_t)analyse_pitch(c2->fixed_sn, c2->fixed_pitch);
	analyse_lpc(c2->fixed_sn, hz, &raw, &residual);

	memset(bits, 0, 8);
	pack(bits, &nbit, voiced[0], 1);
	pack(bits, &nbit, voiced[1], 1);
	pack(bits, &nbit, pitch_index(c2->fixed_pitch), 7);
	pack(bits, &nbit, energy_index(raw, residual), 5);
	int previous = 0;
	for (int i = 0; i < LPC; i++) {
		int target = i == 0 ? hz[i] : hz[i] - previous;
		int lo = 0, hi = 31;
		if (target <= (int)fixed_lsp_cb[i][0]) {
			lo = 0;
		} else if (target >= (int)fixed_lsp_cb[i][31]) {
			lo = 31;
		} else {
			while (lo + 1 < hi) {
				int mid = (lo + hi) / 2;
				if ((int)fixed_lsp_cb[i][mid] <= target)
					lo = mid;
				else
					hi = mid;
			}
			if (target - (int)fixed_lsp_cb[i][lo] > (int)fixed_lsp_cb[i][hi] - target)
				lo = hi;
		}
		pack(bits, &nbit, lo, 5);
		previous += fixed_lsp_cb[i][lo];
	}
}
