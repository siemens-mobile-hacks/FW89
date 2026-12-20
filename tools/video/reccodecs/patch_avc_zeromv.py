# SPDX-License-Identifier: MIT
"""A copy of PV AVC's motion_est.cpp where a search range of 0 means the zero vector only
(the benchmark's no-motion-search mode; the vendored code is not changed)."""
import sys
s = open(sys.argv[1]).read()
m1 = '    /* find initial motion vector & predicted MV*/'
m2 = '            /******************* local refinement ***************************/'
assert s.count(m1) == 1 and s.count(m2) == 1
s = s.replace(m1, '    if (range == 0) { ilow = ihigh = i0; jlow = jhigh = j0; }\n' + m1)
s = s.replace(m2, '''            if (range == 0 && dmin == 65535) {
                cand = ref + i0 + j0 * lx;
                d = (*SAD_Macroblock)(cand, cur, (65535 << 16) | lx, extra_info);
                mvcost = MV_COST(lambda_motion, mvshift, 0, 0, cmvx, cmvy);
                dmin = d + mvcost; imin = i0; jmin = j0; ncand = cand; min_sad = d;
            }
''' + m2)
open(sys.argv[2], 'w').write(s)
