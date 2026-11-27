/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 OpenMerc contributors
 *
 * Cutscene focus pick. No engine services. The post pass reads one depth per
 * tap into this and uses the result; the scope does not.
 *
 * A cutscene frame is a handful of subject depths, not the nearest of nine
 * taps at the optical centre. The centre of the nyc1 intro is the back wall
 * (~452) while the people stand nearer (a figure at the right edge ~33, Sabre
 * ~165). The nearest twelfth of the subject samples, skipping at most a couple
 * of isolated specks by taking that window's lower median, lands on the people.
 * Geometry at 24 units or nearer is the view weapon and is ignored. Sky, past
 * GL3_DOF_SKY_REJECT, is not a subject.
 *
 * The cinematic circle of confusion then subtracts GL3_DOF_CINE_BAND from the
 * relative defocus, so a group at a similar range stays inside the sharp
 * circle. The scope keeps the centre-nearest distance and does not use the band.
 */

#ifndef GL3_DOFPICK_H
#define GL3_DOFPICK_H

#ifdef __cplusplus
extern "C" {
#endif

/* View weapon and hands. Samples at or nearer than this are not a focus. */
#define GL3_DOF_NEAR_REJECT 24.0f

/* Farther than this is sky or an empty far plane, not a subject. */
#define GL3_DOF_SKY_REJECT 4000.0f

/* Relative defocus forgiven on a cutscene, so a group stays sharp together.
   The wide-angle aperture scale is what keeps an establishing shot from
   becoming a tilt-shift smear; this band does not replace it. */
#define GL3_DOF_CINE_BAND 0.40f

/* Nine centre taps, then 8x6 subject taps. The focus shader writes them in this order. */
#define GL3_DOF_SCOPE_N 9
#define GL3_DOF_CINE_N 48
#define GL3_DOF_TAP_N (GL3_DOF_SCOPE_N + GL3_DOF_CINE_N)

/* Nearest sample farther than the view weapon. No sample: 4096. */
float GL3_DofScopeNear(const float *depth, int n);

/* Lower median of the nearest twelfth of subject depths (at least five when
   that many exist). No subject: 4096. The same depths always return the same
   distance. n above 64 uses the first 64. */
float GL3_DofCineFocus(const float *depth, int n);

/* Circle of confusion in pixels. dist at or nearer than the view weapon is 0.
   cinematic subtracts GL3_DOF_CINE_BAND from |dist - focus| / dist before the
   aperture. The result is never above maxcoc. */
float GL3_DofCoc(float dist, float focus, float aperture, float maxcoc, int cinematic);

#ifdef __cplusplus
}
#endif

#endif
