/* SPDX-License-Identifier: MIT */
/* C99 math FFmpeg 9.1 calls that NuttX's libm lacks (FW89's, not FFmpeg's; PROVENANCE). None is
   on a per-pixel or per-sample path: lrintf is in the float IDCT, which the decoders here don't
   select; lrint and llrintf build the audio decoders' window and transform tables at init. */
#include <math.h>

long lrintf(float x) {
	return (long)rintf(x);
}

long lrint(double x) {
	return (long)rint(x);
}

long long llrintf(float x) {
	return (long long)rintf(x);
}

long long llrint(double x) {
	return (long long)rint(x);
}

double exp2(double x) {
	return pow(2.0, x);
}

double hypot(double x, double y) {
	x = fabs(x);
	y = fabs(y);
	double big = x > y ? x : y, small = x > y ? y : x;
	if (big == 0.0 || isinf(big))
		return big;
	double r = small / big;
	return big * sqrt(1.0 + r * r);
}
