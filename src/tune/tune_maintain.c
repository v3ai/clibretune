/* tune_maintain.c - [ConstantsExtensions] maintainConstantValue = name, { expr }.
 *
 * The tuner keeps `name` equal to `expr`, which may read constants and output channels.
 * rusEFI's sensor "Grab" buttons (TPS closed / wide open, pedal, wastegate, ETB PID) rely on
 * it: the command makes the ECU report calibrationMode + calibrationValue for a moment, and
 * an INI line such as  tpsMax = { calibrationMode == 1 ? calibrationValue : tpsMax }  makes
 * the tuner copy the value into the constant. Other lines keep derived settings in step
 * (veLoadSrc follows fuelAlgorithm).
 *
 * Each step evaluates every line. The first step after lt_maintain_reset (a connect, a new
 * INI or tune) only records the results, so connecting never rewrites a tune by itself; after
 * that a constant is written when its expression's result has changed since the previous
 * step and differs from the constant's value. The caller sends the write to the ECU like any
 * edit (Burn keeps it).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <string.h>
#include <math.h>
#include "tune.h"

void lt_maintain_init(lt_maintain *m)
{
    memset(m, 0, sizeof *m);
}

void lt_maintain_free(lt_maintain *m)
{
    size_t i;
    if (m->exprs != NULL) {
        for (i = 0; i < m->n; i++) { lt_expr_free(m->exprs[i]); }
    }
    lt_free(m->exprs);
    lt_free(m->last);
    lt_free(m->have);
    lt_maintain_init(m);
}

void lt_maintain_reset(lt_maintain *m)
{
    m->primed = 0;
}

static void maint_setup(lt_maintain *m, const lt_ini *ini)
{
    size_t i, n = ini->n_maintain_constants;
    lt_maintain_free(m);
    m->ini = ini;
    m->n = n;
    if (n == 0) { return; }
    m->exprs = (lt_expr **)lt_calloc(n, sizeof(lt_expr *));
    m->last = (double *)lt_calloc(n, sizeof(double));
    m->have = (lt_u8 *)lt_calloc(n, 1);
    for (i = 0; i < n; i++) {
        const char *src = ini->maintain_exprs != NULL ? ini->maintain_exprs[i] : NULL;
        m->exprs[i] = src != NULL && src[0] != '\0' ? lt_expr_compile(src, NULL, 0) : NULL;
    }
}

/* how far apart two values of c may be and still be the same stored value */
static double maint_tol(const lt_ini_const *c, double ref)
{
    double t;
    if (c->type == LT_DT_F32 || c->type == LT_DT_F64) {
        t = fabs(ref) * 1e-6;
        return t > 1e-9 ? t : 1e-9;
    }
    t = fabs(c->scale) * 0.5;
    return t > 1e-9 ? t : 1e-9;
}

static lt_bool maint_usable(const lt_ini_const *c)
{
    return c != NULL && !c->is_pc_var && c->type != LT_DT_STRING &&
           c->shape.kind == LT_SH_SCALAR;
}

size_t lt_maintain_step(lt_maintain *m, const lt_ini *ini, const lt_expr_env *env,
                        lt_pagesrc *ps, lt_maintain_note_fn note, void *ud)
{
    size_t i, wrote = 0;
    lt_bool prime;

    if (ini == NULL || env == NULL || ps == NULL) { return 0; }
    if (m->ini != ini || m->n != ini->n_maintain_constants) { maint_setup(m, ini); }
    prime = !m->primed;
    m->primed = 1;
    for (i = 0; i < m->n; i++) {
        const lt_ini_const *c = lt_ini_find_const(ini, ini->maintain_constants[i]);
        lt_bool had = m->have[i] != 0;
        double v, prev = m->last[i], cur, tol;
        int rc;

        m->have[i] = 0;
        if (!maint_usable(c) || m->exprs[i] == NULL) { continue; }
        if (lt_expr_eval_f64(m->exprs[i], env, &v) != 0) { continue; }
        if (v != v || v > 1e300 || v < -1e300) { continue; }     /* NaN / inf */
        m->have[i] = 1;
        m->last[i] = v;
        if (prime || !had) { continue; }
        tol = maint_tol(c, v);
        if (fabs(v - prev) <= tol) { continue; }                 /* result did not change */
        if (c->type == LT_DT_BITS) { rc = lt_ini_const_get_raw(ini, c, ps, 0, &cur); }
        else { rc = lt_ini_const_get(ini, c, ps, 0, &cur); }
        if (rc != 0 || fabs(v - cur) <= tol) { continue; }       /* already that value */
        if (c->type == LT_DT_BITS) { rc = lt_ini_const_set_raw(ini, c, ps, 0, v); }
        else { rc = lt_ini_const_set(ini, c, ps, 0, v); }
        if (rc != 0) { continue; }
        wrote++;
        if (note != NULL) { note(ud, c, cur, v); }
    }
    return wrote;
}
