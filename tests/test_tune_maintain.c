/* test_tune_maintain.c - maintainConstantValue (tune_maintain.c): rusEFI's TPS "Grab Closed" /
 * "Grab Fully Open" buttons, derived settings, and no rewrite of the tune on connect */
#include <string.h>
#include <math.h>
#include "lt.h"
#include "tune/tune.h"
#include "lt_test.h"

/* the shape of the lines in rusEFI's INI (pieces: C89 caps a string literal at 509 chars) */
static const char *const MAINT_INI[] = {
    "[MegaTune]\n signature = \"maint\"\n[Constants]\n pageSize = 32\n page = 1\n"
    " tpsMin = scalar, S16, 0, \"V\", 0.005, 0, 0, 5, 2\n"
    " tpsMax = scalar, S16, 2, \"V\", 0.005, 0, 0, 5, 2\n"
    " fuelAlgorithm = bits, U08, 4, [0:1], \"SD\", \"AlphaN\", \"MAF\", \"Lua\"\n"
    " veLoadSrc = bits, U08, 5, [0:1], \"MAP\", \"TPS\", \"MAF\", \"Lua\"\n"
    " pGain = scalar, F32, 8, \"\", 1, 0, 0, 100, 3\n"
    " label = string, ASCII, 12, 8\n",
    "[OutputChannels]\n ochBlockSize = 8\n"
    " calibrationValue = scalar, F32, 0, \"\", 1, 0\n"
    " calibrationMode = scalar, U08, 4, \"\", 1, 0\n"
    "[ConstantsExtensions]\n",
    " maintainConstantValue = veLoadSrc, { fuelAlgorithm == 0 ? 0 : fuelAlgorithm == 2 ? 1 : 2 }\n"
    " maintainConstantValue = tpsMax, { (calibrationMode == 1 ) ? calibrationValue : tpsMax }\n"
    " maintainConstantValue = tpsMin, { (calibrationMode == 2 ) ? calibrationValue : tpsMin }\n",
    " maintainConstantValue = pGain, { (calibrationMode == 3 ) ? calibrationValue : pGain }\n"
    " maintainConstantValue = nosuch, { 1 }\n"
    " maintainConstantValue = label, { 1 }\n"
    " maintainConstantValue = tpsMin, { 1 + }\n"
};

static lt_ini *load_maint_ini(void)
{
    lt_buf b;
    lt_ini *ini;
    size_t i;
    lt_buf_init(&b);
    for (i = 0; i < LT_COUNTOF(MAINT_INI); i++) { lt_buf_puts(&b, MAINT_INI[i]); }
    ini = lt_ini_load_string(b.data, b.len, NULL, NULL);
    lt_buf_free(&b);
    return ini;
}

LT_STATIC_ASSERT(sizeof(float) == 4, float_is_32_bits);

typedef struct notes {
    int n;
    char last[32];
    double old_v, new_v;
} notes;

static void on_note(void *ud, const lt_ini_const *c, double old_v, double new_v)
{
    notes *s = (notes *)ud;
    s->n++;
    lt_strlcpy(s->last, c->name, sizeof s->last);
    s->old_v = old_v;
    s->new_v = new_v;
}

static void frame(lt_ini_rt *rt, int mode, double value)
{
    lt_u8 f[8];
    float fv = (float)value;
    lt_u32 bits;
    memcpy(&bits, &fv, 4);
    memset(f, 0, sizeof f);
    lt_store_u32be(f, bits);
    f[4] = (lt_u8)mode;
    lt_ini_rt_update(rt, f, sizeof f);
}

static double get(const lt_ini *ini, const lt_pagesrc *ps, const char *name)
{
    double d = -1.0;
    LT_CHECK(lt_ini_get(ini, ps, name, &d) == 0);
    return d;
}

LT_TEST(grab_buttons_and_derived)
{
    lt_ini *ini = load_maint_ini();
    lt_tune *t;
    lt_pagesrc ps;
    lt_varenv env;
    lt_ini_rt *rt;
    lt_maintain m;
    notes s;

    LT_CHECK(ini != NULL);
    if (!ini) return;
    LT_CHECK(ini->n_maintain_constants == 7);
    t = lt_tune_from_defaults(ini);
    ps = lt_tune_pagesrc(t);
    lt_ini_set(ini, &ps, "tpsMin", 0.5);
    lt_ini_set(ini, &ps, "tpsMax", 4.5);
    lt_ini_set(ini, &ps, "fuelAlgorithm", 0);
    lt_ini_set(ini, &ps, "veLoadSrc", 2);      /* out of step with fuelAlgorithm on purpose */
    lt_ini_set(ini, &ps, "pGain", 2.0);
    rt = lt_ini_rt_new(ini);
    lt_varenv_init(&env, ini, &ps, rt, NULL);
    lt_ini_rt_set_parent(rt, &env.consts);
    lt_maintain_init(&m);
    memset(&s, 0, sizeof s);

    /* connect: the first step only records, nothing is rewritten (veLoadSrc stays 2) */
    frame(rt, 0, 0.0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    LT_CHECK_NEAR(get(ini, &ps, "veLoadSrc"), 2, 0);
    LT_CHECK(s.n == 0);

    /* "Grab Fully Open": the ECU reports calibrationMode 1 and the raw volts */
    frame(rt, 1, 4.18);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 1);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMax"), 4.18, 0.0026);
    LT_CHECK(s.n == 1 && strcmp(s.last, "tpsMax") == 0);
    LT_CHECK_NEAR(s.old_v, 4.5, 1e-9);
    /* the mode stays up for a while, then drops: no further writes */
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    frame(rt, 0, 4.18);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMax"), 4.18, 0.0026);

    /* "Grab Closed" */
    frame(rt, 2, 0.62);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 1);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMin"), 0.62, 0.0026);
    LT_CHECK(strcmp(s.last, "tpsMin") == 0);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMax"), 4.18, 0.0026);
    /* Grab Fully Open right after, before the closed mode timed out */
    frame(rt, 1, 4.30);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 1);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMin"), 0.62, 0.0026);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMax"), 4.30, 0.0026);
    frame(rt, 0, 0.0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);

    /* a float constant (ETB PID gain) */
    frame(rt, 3, 1.25);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 1);
    LT_CHECK_NEAR(get(ini, &ps, "pGain"), 1.25, 1e-6);
    frame(rt, 0, 0.0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);

    /* derived setting: editing fuelAlgorithm moves veLoadSrc (AlphaN -> 2 = already there) */
    lt_ini_set(ini, &ps, "fuelAlgorithm", 1);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    lt_ini_set(ini, &ps, "fuelAlgorithm", 2);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 1);
    LT_CHECK_NEAR(get(ini, &ps, "veLoadSrc"), 1, 0);

    /* a reset (reconnect) records again: a mode still up then is not applied */
    lt_maintain_reset(&m);
    frame(rt, 1, 3.0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, on_note, &s) == 0);
    LT_CHECK_NEAR(get(ini, &ps, "tpsMax"), 4.30, 0.0026);

    lt_maintain_free(&m);
    lt_maintain_free(&m);                       /* twice is fine */
    lt_ini_rt_free(rt);
    lt_tune_free(t);
    lt_ini_free(ini);
}

LT_TEST(no_lines_and_bad_args)
{
    static const char *txt =
        "[MegaTune]\n signature = \"x\"\n[Constants]\n pageSize = 4\n page = 1\n"
        " a = scalar, U08, 0, \"\", 1, 0, 0, 255, 0\n";
    lt_ini *ini = lt_ini_load_string(txt, strlen(txt), NULL, NULL);
    lt_tune *t;
    lt_pagesrc ps;
    lt_varenv env;
    lt_maintain m;

    LT_CHECK(ini != NULL);
    if (!ini) return;
    t = lt_tune_from_defaults(ini);
    ps = lt_tune_pagesrc(t);
    lt_varenv_init(&env, ini, &ps, NULL, NULL);
    memset(&m, 0, sizeof m);                    /* all-zero is a valid initial state */
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, NULL, NULL) == 0);
    LT_CHECK(lt_maintain_step(&m, ini, &env.env, &ps, NULL, NULL) == 0);
    LT_CHECK(lt_maintain_step(&m, NULL, &env.env, &ps, NULL, NULL) == 0);
    LT_CHECK(lt_maintain_step(&m, ini, NULL, &ps, NULL, NULL) == 0);
    lt_maintain_free(&m);
    lt_tune_free(t);
    lt_ini_free(ini);
}

int main(void)
{
    LT_RUN(grab_buttons_and_derived);
    LT_RUN(no_lines_and_bad_args);
    LT_TEST_MAIN_END
}
