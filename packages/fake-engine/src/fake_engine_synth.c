/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Derived from NDG's ndg_nsound (cohaolain/ndg), GPL-3.0-or-later, with
 * attribution kept in the original comment below. Adapted for the SCOURGE
 * fake-engine package: binary name and staging only, engine logic unchanged.
 */
/* ndg_nsound: N Sound proof of concept. A RAM-only "virtual engine" for the Inster, synthesised on the head unit.
 *
 * WHAT: follows the car's own data (speed, motor torque, accelerator, brake, regen paddles) from ndg_canrx's fast feed
 * (/tmp/.ndg_fast.json, 100 ms, receive-only) and synthesises an engine sound: a virtual crank whose firing pulses
 * drive exhaust resonators, plus intake, turbo, blow-off, overrun crackle/bangs, shift cuts and rev-matched blips.
 * A virtual gearbox maps road speed to engine rpm; the regen paddles (can1 0x202 level steps) act as gear paddles.
 * Output: raw PCM S16_LE 48 kHz stereo on stdout, piped by n-sound/start.sh into `aplay -D main_mixer` (the media
 * dmix, hw:0,2). SOUND ONLY: it changes nothing about how the car drives. It never opens a CAN socket, never calls
 * D-Bus/MICOM, never touches the exterior pedestrian sound (AVAS is its own ECU). It writes only stdout, its status
 * file in /tmp and (render mode) the WAV you name.
 *
 * MODES
 *   ndg_nsound run                         live: fast feed -> PCM on stdout (real-time paced; settings re-read every 1 s)
 *   ndg_nsound demo [secs]                 a scripted parked "drive" (start-up, revs, full-throttle run, crackle, braking
 *                                          downshifts) -> stdout. Doubles as the audio-path test.
 *   ndg_nsound tone [secs]                 test chime (-20 dBFS) -> stdout
 *   ndg_nsound render <trace.tsv|demo> <out.wav> [profile]   offline, same engine (host tests / listening)
 *   ndg_nsound list                        the profile library
 * Inputs (env, for tests): NS_FAST (feed path), NS_STATUS (status JSON path, "-" = none), NS_SETTINGS (settings path).
 * Settings (ndg-settings.conf -> /tmp/.ndg_settings.conf, KEY=digits): NSOUND_PROFILE (0-7), NSOUND_VOL (10-100 %),
 * NSOUND_POPS (0 off, 1 mild, 2 wild), NSOUND_SHIFTS (1 virtual gearbox, 0 one long gear), NSOUND_PADDLE (1 regen
 * paddles = gear paddles), NSOUND_IDLE_S (engine "auto stop" after N s standing still, 0 = never), NSOUND_MAXKMH
 * (fade out above this speed, 0 = no limit). v3: NSOUND_START (0 instant, 1 quick catch, 2 starter), NSOUND_PRND
 * (1 = react to the real gear selector: P/N = neutral, a clunk on engaging D/R, reverse whine), NSOUND_LIFT (crackle sensitivity:
 * 0 hard lift-offs only, 1 normal, 2 any lift), NSOUND_POPS 3 = race. Volume: 50 % is about twice the old 100 %, with a limiter.
 * Status JSON (/tmp/.ndg_nsound.json, 5 Hz): {"T","st","pf","pi","rpm","g","ld","ov","thr","spd","tq","ap","brk","rgl",
 *   "hold","vol","pk","shifts","pops","in_age","ev"}.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>

#define SR 48000
#define BLK 240                 /* 5 ms control block */
#define NPROF 8
#define TQMAX 140.0             /* Nm: Inster LR motor peak ~147; drive max seen 136 */
#define AP_FULL 120.0           /* can1 0x200 B4 raw at "full" (drive max seen 127) */

static double clampd(double v, double a, double b){ return v < a ? a : (v > b ? b : v); }
static double lerp(double a, double b, double t){ return a + (b - a) * t; }
static uint32_t rs = 0x9E3779B9u;
static double rnd(void){ rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5; return (rs >> 8) * (1.0 / 16777216.0); }   /* [0,1) */
static double nz(void){ return rnd() * 2.0 - 1.0; }
static double now_s(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec * 1e-9; }

/* ------------------------------------------------------------------ profile library */
typedef struct {
  const char *name, *desc;
  int ncyl; double cycle; double fire[12], amp[12], pan[12];
  double idle, redline, limiter; int ngear; double top[8];   /* top[g] = km/h at redline in gear g+1 */
  /* v2 timbre (after the first on-car listen: "wave-generated, lacking bass, buzzy"):
     pipe   exhaust pipe length (m) -> delay-line resonator (round trip 2L/343 s), fb its feedback (0..0.8)
     muff   muffler low-pass base (Hz), opened by load and rpm x bright
     sub    firing-order "weight" tone (fundamental sine, the interior boom), half = half-order burble (uneven engines)
     rough  cycle-to-cycle amplitude scatter + combustion noise, pw = blowdown pulse width (fraction of the firing gap) */
  double pipe, fb, muff, bright, sub, half, rough, pw, turbo, intake, crackle, whine, jitter;
  int synth;                                                  /* 1 = not an engine: electric "sci-fi" voice */
} prof_t;

static const prof_t P[NPROF] = {
  { "N 2.0T", "inline-4 turbo hot hatch: crisp, turbo whoosh, crackle on lift", 4, 720, {0,180,360,540}, {1,.94,1.04,.92}, {-.1,.1,-.05,.05},
    850, 6750, 6900, 7, {38,52,68,88,112,142,180},  2.2,.55,380,.9, .6,.06, .28,.38, .25,.25,1.2,0,.012, 0 },
  { "V8", "crossplane V8: deep burble, supercharger whine", 8, 720, {0,98,180,262,360,448,540,622}, {1,.82,.86,1,.8,1,.94,.78}, {-.35,.35,.35,-.35,.35,-.35,-.35,.35},
    700, 6800, 6950, 6, {45,68,95,125,160,205},      2.8,.6,200,.6, 1.2,.4, .32,.42, 0,.2,1.3,.12,.02, 0 },
  { "Flat-6", "boxer six: high-revving howl", 6, 720, {0,120,240,360,480,600}, {1,.97,1,.98,1,.96}, {-.2,.2,-.2,.2,-.2,.2},
    900, 9000, 9200, 7, {45,62,82,105,132,165,205},  1.9,.5,260,.7, .9,.05, .18,.32, 0,.3,.9,0,.008, 0 },
  { "I5 turbo", "inline-5 turbo: off-beat warble, big turbo", 5, 720, {0,144,288,432,576}, {1,.9,1.05,.95,.88}, {-.1,.05,.1,-.05,0},
    850, 7000, 7150, 7, {40,55,72,93,118,150,190},   2.4,.55,360,.9, .6,.22, .28,.38, .3,.25,1.1,0,.015, 0 },
  { "V12", "V12: smooth, silky scream", 12, 720, {0,60,120,180,240,300,360,420,480,540,600,660}, {1,.98,1,.97,1,.99,1,.98,1,.97,1,.99},
    {-.25,.25,-.25,.25,-.25,.25,-.25,.25,-.25,.25,-.25,.25}, 750, 8500, 8700, 7, {55,75,98,125,155,190,235}, 1.8,.45,240,.6, 1.1,.0, .12,.3, 0,.3,.8,0,.005, 0 },
  { "Rotary", "2-rotor: buzzy brap, wild overrun", 2, 360, {0,180}, {1,.95}, {-.05,.05},
    900, 9000, 9200, 6, {45,65,88,115,148,190},      1.6,.5,380,.9, .7,.1, .45,.25, 0,.2,1.6,0,.03, 0 },
  { "V-twin", "90-degree V-twin: lumpy, loud pulses", 2, 720, {0,270}, {1,.92}, {-.15,.15},
    1000, 10000, 10300, 6, {40,58,78,100,125,155},   2.0,.55,300,.9, .8,.3, .35,.45, 0,.2,1.3,0,.03, 0 },
  { "Electric+", "not an engine: a synth voice on motor speed, no gears", 0, 720, {0}, {0}, {0},
    0, 12000, 12000, 1, {150},                        0,0,0,1.0, 0,0, 0,0, 0,0,0,0,0, 1 },
};
static double pnorm[NPROF];

/* ------------------------------------------------------------------ biquad */
typedef struct { double b0,b1,b2,a1,a2, z1,z2; } bq_t;
static void bq_bp(bq_t *f, double fc, double q){            /* RBJ band-pass, 0 dB peak */
  if (fc > SR*0.45) fc = SR*0.45; double w = 2*M_PI*fc/SR, al = sin(w)/(2*q), a0 = 1 + al;
  f->b0 = al/a0; f->b1 = 0; f->b2 = -al/a0; f->a1 = -2*cos(w)/a0; f->a2 = (1-al)/a0; }
static void bq_lp(bq_t *f, double fc, double q){
  if (fc > SR*0.45) fc = SR*0.45; double w = 2*M_PI*fc/SR, al = sin(w)/(2*q), c = cos(w), a0 = 1 + al;
  f->b0 = (1-c)/2/a0; f->b1 = (1-c)/a0; f->b2 = f->b0; f->a1 = -2*c/a0; f->a2 = (1-al)/a0; }
static void bq_hp(bq_t *f, double fc, double q){
  double w = 2*M_PI*fc/SR, al = sin(w)/(2*q), c = cos(w), a0 = 1 + al;
  f->b0 = (1+c)/2/a0; f->b1 = -(1+c)/a0; f->b2 = f->b0; f->a1 = -2*c/a0; f->a2 = (1-al)/a0; }
static inline double bq(bq_t *f, double x){                 /* transposed direct form II */
  double y = f->b0*x + f->z1; f->z1 = f->b1*x - f->a1*y + f->z2; f->z2 = f->b2*x - f->a2*y; return y; }

/* ------------------------------------------------------------------ inputs + settings */
typedef struct { double spd, tq, mkw, lon; int rgl, ap, brk, prnd, fresh; } in_t;      /* ap/brk/prnd -1 = not in the feed */
typedef struct { int prof, vol, pops, shifts, paddle, idle_s, maxkmh, fly, reverb, start, prnd, lift, popvol; } set_t;
static set_t S = { 0, 50, 1, 1, 1, 20, 0, 2, 1, 1, 1, 1, 40 };
static const char *p_choices = "/tmp/.ndg_tap/aa";   /* the hub's choice files (NSOUND_<KEY>_<v>, newest atime = the latest pick) */

static const char *p_fast = "/tmp/.ndg_fast.json", *p_status = "/tmp/.ndg_nsound.json", *p_set = "/tmp/.ndg_settings.conf";

static int geti(const char *buf, const char *key, int dflt){        /* KEY=digits at a line start */
  char k[48]; int n = snprintf(k, sizeof k, "%s=", key); const char *p = buf;
  while (p && *p){ if (!strncmp(p, k, n)){ p += n; return (*p >= '0' && *p <= '9') ? atoi(p) : dflt; }
                   p = strchr(p, '\n'); if (p) p++; }
  return dflt; }
static void read_settings(void){
  char b[4096] = ""; FILE *f = fopen(p_set, "r"); if (f){ size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0; }
  S.prof = geti(b, "NSOUND_PROFILE", S.prof); if (S.prof < 0 || S.prof >= NPROF) S.prof = 0;
  S.vol = (int)clampd(geti(b, "NSOUND_VOL", S.vol), 0, 100);
  S.pops = (int)clampd(geti(b, "NSOUND_POPS", S.pops), 0, 3);
  S.shifts = geti(b, "NSOUND_SHIFTS", S.shifts) ? 1 : 0;
  S.paddle = geti(b, "NSOUND_PADDLE", S.paddle) ? 1 : 0;
  S.idle_s = (int)clampd(geti(b, "NSOUND_IDLE_S", S.idle_s), 0, 3600);
  S.maxkmh = (int)clampd(geti(b, "NSOUND_MAXKMH", S.maxkmh), 0, 300);
  S.fly = (int)clampd(geti(b, "NSOUND_FLY", S.fly), 1, 3);
  S.reverb = (int)clampd(geti(b, "NSOUND_REVERB", S.reverb), 0, 3);
  S.start = (int)clampd(geti(b, "NSOUND_START", S.start), 0, 2);
  S.prnd = geti(b, "NSOUND_PRND", S.prnd) ? 1 : 0;
  S.lift = (int)clampd(geti(b, "NSOUND_LIFT", S.lift), 0, 2);
  S.popvol = (int)clampd(geti(b, "NSOUND_POPVOL", S.popvol), 0, 100);
  /* a pick on the hub page applies at once (the save tap that rewrites the settings file can take seconds): for each
     NSOUND_ key the newest-atime choice file wins if it is newer than the settings file */
  struct stat ss; time_t smt = stat(p_set, &ss) == 0 ? ss.st_mtime : 0;
  DIR *d = p_choices ? opendir(p_choices) : NULL; if (!d) return;
  static const char *K[] = { "PROFILE", "VOL", "POPS", "SHIFTS", "PADDLE", "FLY", "REVERB", "START", "PRND", "LIFT", "IDLE_S", "POPVOL" }; enum { NK = 12 };
  time_t best[NK] = {0}; int val[NK] = {0};
  struct dirent *e; char path[512];
  while ((e = readdir(d))){
    if (strncmp(e->d_name, "NSOUND_", 7)) continue;
    for (int k = 0; k < NK; k++){ size_t l = strlen(K[k]); const char *q = e->d_name + 7;
      if (strncmp(q, K[k], l) || q[l] != '_' || q[l+1] < '0' || q[l+1] > '9') continue;
      snprintf(path, sizeof path, "%s/%s", p_choices, e->d_name);
      if (stat(path, &ss) == 0 && ss.st_atime > best[k]){ best[k] = ss.st_atime; val[k] = atoi(q + l + 1); } } }
  closedir(d);
  for (int k = 0; k < NK; k++){ if (!best[k] || best[k] <= smt) continue;
    switch (k){ case 0: if (val[k] >= 0 && val[k] < NPROF) S.prof = val[k]; break; case 1: S.vol = (int)clampd(val[k], 0, 100); break;
      case 2: S.pops = (int)clampd(val[k], 0, 3); break; case 3: S.shifts = val[k] ? 1 : 0; break; case 4: S.paddle = val[k] ? 1 : 0; break;
      case 5: S.fly = (int)clampd(val[k], 1, 3); break; case 6: S.reverb = (int)clampd(val[k], 0, 3); break;
      case 7: S.start = (int)clampd(val[k], 0, 2); break; case 8: S.prnd = val[k] ? 1 : 0; break; case 9: S.lift = (int)clampd(val[k], 0, 2); break;
      case 10: S.idle_s = (int)clampd(val[k], 0, 3600); break; case 11: S.popvol = (int)clampd(val[k], 0, 100); break; } } }

static int jnum(const char *b, const char *key, double *v){        /* "key":<number> (first match) */
  char k[32]; snprintf(k, sizeof k, "\"%s\":", key); const char *p = strstr(b, k); if (!p) return 0;
  char *e; double x = strtod(p + strlen(k), &e); if (e == p + strlen(k)) return 0; *v = x; return 1; }
/* live feed: returns 1 when it parsed; *T = the feed's own timestamp (freshness = T advancing) */
static int read_fast(in_t *in, double *T){
  char b[1024]; int fd = open(p_fast, O_RDONLY); if (fd < 0) return 0; ssize_t n = read(fd, b, sizeof b - 1); close(fd);
  if (n <= 0) return 0; b[n] = 0; double v;
  if (!jnum(b, "T", T)) return 0;
  in->spd = jnum(b, "spd", &v) ? v : 0; in->lon = jnum(b, "lon", &v) ? v : 0;
  in->tq = jnum(b, "tq", &v) ? v : 0; in->mkw = jnum(b, "mkw", &v) ? v : 0;
  in->rgl = jnum(b, "rgl", &v) ? (int)v : -1;
  in->ap = jnum(b, "ap", &v) ? (int)v : -1; in->brk = jnum(b, "brk", &v) ? (int)v : -1;
  in->prnd = jnum(b, "prnd", &v) ? (int)v : -1;
  return 1; }

/* ------------------------------------------------------------------ engine state */
static struct {
  const prof_t *p; int pi;
  double gk[8];                                  /* rpm per km/h per gear */
  double rpm, rtgt; int gear, neutral; double since_shift, hold, cut, blip, blip_rpm, crackle_t, still_t, startup, off_fade, shut;   /* shut > 0: engine winding down (s left) */
  int engine_on, stopping;                       /* 0 = "auto stop" (silent), 1 = running; stopping = the process is ending (no restart) */
  double spd, tq, thr, load, ovr, lon; int brk, brk_prev, rgl_prev; double load_hist[8]; int lh_i;
  double spool, bov, bang, thump, thump_ph, thump_f, bang_pan, zap, zap_f;
  double to_next; int cyl; double pulse_pan;
  double pw_n, pw_k, pa, pnz;                    /* current blowdown pulse: width (samples), position, amplitude, noise share */
  double theta_w, sph[4], ord_ph, half_ph, o2_ph;       /* whine / synth phases, firing-order + half-order tone phases */
  float dlL[4096], dlR[4096]; int wi; double wgL, wgR; int dL, dR;   /* exhaust pipe delay lines (waveguide) */
  bq_t mufL, mufR, shL, shR, tL, tR, inL, inR, bovf, hpL, hpR, syL, syR;
  double dcL, dcR, dcxL, dcxR, master, mtgt, pk; long nshift, npop; char ev[64]; double ev_t;
  double clock;
  int st_mode; double st_len; int prnd, prnd_prev; double rev_ph;   /* v3: start style, gear selector (-1 unknown), reverse whine */
  double pop, pop_ph, pop_f; bq_t crL, crR;                         /* v3 bangs: snap (band-passed) + body + thump */
  double evf, evph[16], evlfo[8]; bq_t ewL, ewR;                    /* v3 Electric+: glide pitch, pad partials, LFOs, warp */
  double lim;                                                       /* v3 output limiter gain */
} E;
static int g_cal;                                /* calibrate(): sample() returns the raw signal (no master / limiter) */
#define STN 4096
static float sintab[STN + 1];
static inline double fsin(double ph){ double x = ph * STN; int i = (int)x; double f = x - i; i &= STN - 1; return sintab[i] + (sintab[i+1] - sintab[i]) * f; }   /* ph in [0,1) */


static int g_logev = 0;                          /* realtime modes: every event also to stderr (-> the nsound log on the stick) */
static void ev(const char *s){ snprintf(E.ev, sizeof E.ev, "%s", s); E.ev_t = E.clock;
  if (g_logev){ time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm);
    fprintf(stderr, "%02d:%02d:%02d ev: %s (rpm %.0f gear %d spd %.1f)\n", tm.tm_hour, tm.tm_min, tm.tm_sec, s, E.rpm, E.gear, E.spd); } }

static void engine_init(int pi){
  E.p = &P[pi]; E.pi = pi;
  for (int g = 0; g < E.p->ngear; g++) E.gk[g] = E.p->redline / E.p->top[g];
  memset(E.dlL, 0, sizeof E.dlL); memset(E.dlR, 0, sizeof E.dlR); E.wgL = E.wgR = 0; E.pw_k = E.pw_n = 0;
  if (E.p->pipe > 0){ E.dL = (int)(2 * E.p->pipe / 343.0 * SR); E.dR = (int)(2 * E.p->pipe * 1.07 / 343.0 * SR);   /* L/R pipes differ a little */
    if (E.dL > 4000) E.dL = 4000; if (E.dR > 4000) E.dR = 4000; }
  bq_lp(&E.shL, 140, 0.7); bq_lp(&E.shR, 140, 0.7);                                  /* low-shelf helper (bass boost) */
  bq_hp(&E.hpL, 25, 0.7); bq_hp(&E.hpR, 25, 0.7); bq_bp(&E.bovf, 2600, 1.2);
  bq_bp(&E.crL, 2100, 0.8); bq_bp(&E.crR, 2400, 0.8); if (E.lim <= 0) E.lim = 1;
  E.cyl = 0; E.to_next = 0;
  if (E.gear < 1 || E.gear > E.p->ngear) E.gear = 1;
  if (E.rpm <= 0) E.rpm = E.p->idle; }

/* one bang: broadband crack + low thump */
static void bang(double a){
  if (S.pops == 0 || E.p->synth) return;
  static const double PS[4] = { 0, 0.6, 1.0, 1.3 };
  a *= PS[S.pops] * E.p->crackle;
  /* v3 (on-car: "crackle doesn't seem to happen"; the drive replay had 167 pops in 260 s, all inaudible): v2's bang was a 12 ms
     tick + a 38-70 Hz thump that door speakers barely play. Now a 2 kHz snap, a 120-200 Hz pop body and an 70-100 Hz thump. */
  if (a > E.bang) E.bang = a; E.pop = a; E.pop_ph = 0; E.pop_f = 120 + 80*rnd();
  E.thump = a * 0.9; E.thump_ph = 0; E.thump_f = 70 + 30*rnd(); E.bang_pan = nz()*0.6; E.npop++; }
/* engine (re)start in the chosen style: 0 instant, 1 quick catch (no starter; picks up at the revs you're at), 2 starter */
static void engine_wake(int moving){
  E.st_mode = S.start;
  if (E.st_mode == 0){ E.startup = E.st_len = 0; if (moving && !E.p->synth) E.rpm = fmax(E.p->idle, E.spd * E.gk[E.gear-1]); else if (!E.p->synth) E.rpm = E.p->idle; }
  else if (E.st_mode == 1){ E.startup = E.st_len = 0.35; if (!E.p->synth) E.rpm = moving ? 0.85 * fmax(E.p->idle, E.spd * E.gk[E.gear-1]) : 0.7 * E.p->idle; }
  else { E.startup = E.st_len = 0.9; if (!E.p->synth) E.rpm = 200; } }

static void shift_to(int g, int up, const char *why){
  if (g < 1 || g > E.p->ngear || g == E.gear) return;
  E.gear = g; E.since_shift = 0; E.nshift++;
  if (up){ E.cut = E.thr > 0.3 ? 0.075 : 0.04; if (E.thr > (S.pops == 3 ? 0.3 : 0.55)) bang(0.75 + 0.3*rnd()); }
  else { E.blip = 0.16; E.blip_rpm = E.spd * E.gk[g-1] * 1.07; E.crackle_t = 0.7; }
  char b[64]; snprintf(b, sizeof b, "%s %d (%s)", up ? "upshift" : "downshift", g, why); ev(b); }

/* control update, every BLK samples */
static void control(const in_t *in, double dt){
  const prof_t *p = E.p; E.clock += dt;
  /* inputs, smoothed (10 Hz steps -> no zipper) */
  E.spd += (in->spd - E.spd) * clampd(dt / 0.05, 0, 1);                     /* v2: lighter smoothing (latency) */
  E.tq += (in->tq - E.tq) * clampd(dt / 0.03, 0, 1); E.lon = in->lon;
  double apn = in->ap >= 0 ? clampd(in->ap / AP_FULL, 0, 1) : -1;
  double tqn = clampd(E.tq / TQMAX, -1, 1);
  double thr = apn >= 0 ? fmax(tqn, apn) : fmax(tqn, 0);                     /* pedal leads, torque confirms */
  if (apn >= 0 && apn < 0.03 && tqn < 0.05) thr = 0;
  E.thr += (thr - E.thr) * clampd(dt / (thr > E.thr ? 0.02 : 0.10), 0, 1);
  int braking = in->brk == 1 || (in->brk < 0 && E.lon < -3.0);
  E.brk = braking;
  double ovr = 0; if (E.thr < 0.04 && E.spd > 4) ovr = clampd(0.15 + fmax(-E.tq, 0) / 90.0, 0, 1);
  /* v3.1 (on-car, parked: 0 pops all session): revs falling with the throttle shut in P/N / standing = overrun too */
  else if (E.thr < 0.04 && E.spd <= 4 && E.rpm > p->idle + 1200 && !p->synth) ovr = clampd((E.rpm - p->idle - 1000) / 6000.0, 0.05, 0.4);
  E.ovr += (ovr - E.ovr) * clampd(dt / 0.1, 0, 1);
  /* lift-off detector: throttle fell from high to < 0.08 within ~0.4 s. v3.1: the history is sampled every 50 ms (8 x 50 ms);
     before it took one sample per 5 ms block = a 40 ms window, which the 0.1 s throttle smoothing can never cross -> it never fired */
  static double lh_t; lh_t += dt; if (lh_t >= 0.05){ lh_t = 0; E.load_hist[E.lh_i++ % 8] = E.thr; }
  double mx = E.thr; for (int k = 0; k < 8; k++) if (E.load_hist[k] > mx) mx = E.load_hist[k];
  static double lift_guard; lift_guard -= dt;
  static const double LIFT_MX[3] = { 0.45, 0.25, 0.12 }, LIFT_RPM[3] = { 2300, 1700, 1300 };
  if (mx > LIFT_MX[S.lift] && E.thr < 0.08 && lift_guard <= 0 && E.rpm > LIFT_RPM[S.lift]){ static const double CT[4] = { 0, 0.45, 0.8, 1.1 }; E.crackle_t = CT[S.pops]; bang(0.9 + 0.3*rnd()); lift_guard = 1.0; ev("lift-off crackle");
    if (E.spool > 0.5 && p->turbo > 0) E.bov = E.spool * p->turbo; }

  /* engine auto-stop / start */
  /* v2: wake on moving (raw speed), accelerator, a brake press or a regen/paddle change (on-car: D + rolling did not wake it) */
  int brk_press = in->brk == 1 && E.brk_prev != 1; E.brk_prev = in->brk;
  int rgl_chg = in->rgl >= 0 && in->rgl <= 15 && E.rgl_prev >= 0 && in->rgl != E.rgl_prev;
  /* gear selector (v3, NSOUND_PRND): -1 = not in the feed. Changing gear also wakes the engine. */
  int prnd = S.prnd ? in->prnd : -1, prnd_chg = prnd >= 0 && E.prnd_prev >= 0 && prnd != E.prnd_prev;
  int still = in->spd < 0.5 && E.spd < 1.0 && apn < 0.05 && in->tq <= 5.0;
  E.still_t = still ? E.still_t + dt : 0;
  if (E.engine_on && S.idle_s > 0 && E.still_t > S.idle_s){ E.engine_on = 0; E.shut = 1.3; ev("auto stop (standing still): winding down"); }
  int creep = in->tq > 5.0; /* in D with the brake released (on-car: 12 Nm, 0 km/h) */
  if (!E.engine_on && !E.stopping && (!still || apn > 0.05 || brk_press || rgl_chg || creep || prnd_chg)){ E.engine_on = 1; E.still_t = 0;
    int moving = in->spd >= 0.5 || E.spd >= 1.0; engine_wake(moving);
    ev(moving ? "start (moving)" : (apn > 0.05 ? "start (accelerator)" : (brk_press ? "start (brake)" : (creep ? "start (drive torque)" : (prnd_chg ? "start (gear selector)" : "start (regen/paddle)"))))); }
  /* engaging D or R from P/N: the drivetrain takes up -> a clunk and a small rev dip; into P: settle */
  if (prnd_chg && E.engine_on && !E.p->synth){
    if ((E.prnd_prev == 1 || E.prnd_prev == 3) && (prnd == 0 || prnd == 2)){ E.rpm = fmax(E.p->idle * 0.8, E.rpm - 220); E.thump = 0.45; E.thump_ph = 0; E.thump_f = 62; ev(prnd == 2 ? "engaged R" : "engaged D"); }
    else if (prnd == 1) ev("park"); else if (prnd == 3) ev("neutral"); }
  if (prnd >= 0) E.prnd_prev = prnd; E.prnd = prnd;
  /* volume: up over 0.15 s when running; winding down = a 1.3 s ramp (shaped), then silent */
  if (E.shut > 0){ E.shut -= dt; if (E.shut < 0) E.shut = 0; }
  if (E.engine_on) E.off_fade += (1.0 - E.off_fade) * clampd(dt / 0.15, 0, 1);
  else { double f = E.shut > 0 ? pow(E.shut / 1.3, 0.8) : 0; if (f < E.off_fade) E.off_fade = f; }

  /* paddles: regen level steps (1..4; 15 = Smart Cruise / not READY and -1 = unknown are ignored) */
  int rg = in->rgl;
  if (S.paddle && S.shifts && !p->synth && rg >= 0 && rg <= 4 && E.rgl_prev >= 0 && E.rgl_prev <= 4 && rg != E.rgl_prev && E.spd > 3){
    if (rg > E.rgl_prev){ int g = E.gear - 1; if (g >= 1 && E.spd * E.gk[g-1] < p->limiter - 250){ shift_to(g, 0, "paddle"); E.hold = 6; }
                          else ev("paddle downshift refused (over-rev)"); }
    else { int g = E.gear + 1; if (g <= p->ngear){ shift_to(g, 1, "paddle"); E.hold = 6; } } }
  if (rg >= 0) E.rgl_prev = rg;
  if (E.hold > 0) E.hold -= dt;

  /* virtual gearbox -> target rpm */
  E.since_shift += dt;
  E.neutral = E.spd < 1.0 || E.prnd == 1 || E.prnd == 3;                     /* P / N (gear selector) = free revs */
  double tgt;
  if (p->synth) tgt = E.spd * 82.0;                                          /* real motor rpm (~82 rpm per km/h) */
  else if (E.neutral){ E.gear = 1; tgt = p->idle + (apn > 0 ? apn : 0) * (p->limiter - p->idle);
    if (apn > 0.9) tgt = p->limiter + 400; }   /* v3.2: flat out in P/N bounces off the limiter (the flywheel only ever approached it) */
  else if (!S.shifts){ tgt = p->idle + E.spd * (p->redline * 0.92 - p->idle) / 160.0; }
  else {
    double wr = E.spd * E.gk[E.gear-1];
    double up = lerp(2300, p->redline - 250, pow(clampd(E.thr, 0, 1), 0.8));
    double dn = braking ? fmin(3400, p->redline * 0.5) : lerp(1300, 3600, E.thr);
    /* upshift: on load at the load-dependent point; off load (overrun) the gear is HELD (engine braking + crackle, like
       N mode) unless it would hit the limiter. A paddle "hold" (manual, 6 s) blocks auto upshifts: the limiter bounces. */
    int ovr_hold = E.thr < 0.1 && E.spd > 4;
    if (E.hold <= 0 && E.gear < p->ngear && E.since_shift > 0.5 && ((!ovr_hold && wr > up) || wr > p->redline - 150)) shift_to(E.gear + 1, 1, "auto");
    /* downshift: braking (rev-matched blips) always; lugging always; otherwise only in auto */
    else if (E.gear > 1 && E.since_shift > (braking ? 0.35 : 0.5) && E.spd * E.gk[E.gear-2] < p->redline - 600 &&
             ((braking && wr < dn) || wr < 1050 || (E.hold <= 0 && (wr < dn || (E.thr > 0.85 && wr < p->redline * 0.55)))))
      shift_to(E.gear - 1, 0, braking ? "braking" : (E.thr > 0.85 ? "kickdown" : "auto"));
    wr = E.spd * E.gk[E.gear-1];
    tgt = wr;
    if (E.gear == 1 && E.spd < 20) tgt = fmax(wr, p->idle + E.thr * 1600);   /* clutch slip at launch */
    tgt = fmax(tgt, p->idle * 0.95);
  }
  if (E.blip > 0){ E.blip -= dt; tgt = fmax(tgt, E.blip_rpm); }
  if (E.startup > 0){ E.startup -= dt; double s = E.st_len - E.startup;
    if (E.st_mode == 2) tgt = s < 0.45 ? 260 : fmax(tgt, p->idle + 1100 * exp(-(s-0.45)/0.25));   /* starter: crank, catch, flare */
    else tgt += (E.neutral ? 420 : 140) * exp(-s / 0.12); }                                        /* quick catch: a short flare from where it is */
  E.rtgt = tgt;
  if (E.neutral && !p->synth && E.startup <= 0){
    /* flywheel (NSOUND_FLY 1 light / 2 medium / 3 heavy): revs at standstill rise and fall through a time constant */
    static const double TU[4] = { 0, 0.07, 0.16, 0.32 }, TD[4] = { 0, 0.30, 0.70, 1.40 };
    double tau = tgt > E.rpm ? TU[S.fly] : TD[S.fly]; E.rpm += (tgt - E.rpm) * (1 - exp(-dt / tau));
  } else {
    double rate = tgt > E.rpm ? (E.neutral ? 14000 : (E.blip > 0 ? 30000 : 9000)) : (E.cut > 0 ? 16000 : 6000);
    double d = tgt - E.rpm; double st = rate * dt; E.rpm += d > st ? st : (d < -st ? -st : d); }
  /* rev limiter: bounce */
  /* rev limiter: bounce. v3.2 (on-car: "no overrun at full revs at standstill"): every cut crackles a little (the fuel cut fires into a hot
     exhaust), harder on wild/race */
  if (!p->synth && E.rpm >= p->limiter){ E.rpm = p->limiter - 220; E.cut = 0.035; if (S.pops && rnd() < (S.pops >= 2 ? 0.8 : 0.5)) bang(0.35 + 0.35 * rnd()); if (S.pops >= 2) E.crackle_t = fmax(E.crackle_t, 0.12); ev("limiter"); }
  if (!E.engine_on && !p->synth){                                            /* switched off: revs fall away to a stop */
    E.rpm += (40 - E.rpm) * clampd(dt / 0.35, 0, 1); if (E.rpm < 60) E.rpm = 60; E.blip = 0; }
  if (E.cut > 0) E.cut -= dt;
  if (E.crackle_t > 0) E.crackle_t -= dt;
  if (E.rpm < 200) E.rpm = 200;

  /* load (drives loudness + brightness): throttle, plus a fake load during blips; low during cuts */
  double ld = E.thr; if (E.blip > 0) ld = fmax(ld, 0.55); if (E.cut > 0) ld *= 0.15;
  E.load += (ld - E.load) * clampd(dt / 0.03, 0, 1);
  /* turbo spool */
  double sp = clampd(E.load * 1.2 * (E.rpm / (0.55 * p->redline)), 0, 1);
  E.spool += (sp - E.spool) * clampd(dt / (sp > E.spool ? 0.6 : 0.25), 0, 1);

  /* filters that follow rpm/load */
  double fm = p->muff * (1 + 1.6 * E.load * p->bright) + 0.10 * E.rpm * p->bright + 300 * E.ovr;   /* muffler opens with load */
  bq_lp(&E.mufL, fm, 0.75); bq_lp(&E.mufR, fm * 1.03, 0.75);
  double ftone = 2200 + 2500 * E.load;                                       /* overall top end: keeps noise from hissing */
  bq_lp(&E.tL, ftone, 0.7); bq_lp(&E.tR, ftone * 1.02, 0.7);
  bq_bp(&E.inL, 900 + E.rpm * 0.18, 1.0); bq_bp(&E.inR, 950 + E.rpm * 0.18, 1.0);
  if (p->synth){ double br = clampd(0.25 + 0.6 * fabs(E.load) + E.spd / 150.0 + 0.5 * E.ovr, 0, 1), fc = 700 + 4800 * br;
    bq_lp(&E.syL, fc, 0.7); bq_lp(&E.syR, fc * 1.01, 0.7);
    double fw = 300 + 2600 * E.load + 18 * E.spd; bq_bp(&E.ewL, fw, 2.2); bq_bp(&E.ewR, fw * 1.07, 2.2); }

  /* master: volume, stale input, speed cap, auto stop */
  double m = 2.0 * pow(S.vol / 50.0, S.vol > 50 ? 2.2 : 1.3) * pnorm[E.pi];  /* v3: 50 % = ~2x the old 100 %; v3.2: steeper above 50 (100 % ~ 9x) - the limiter holds the peaks */
  if (!in->fresh) m = 0;
  if (S.maxkmh > 0 && E.spd > S.maxkmh) m = 0;
  E.mtgt = m * E.off_fade;
  if (E.ev_t > 0 && E.clock - E.ev_t > 3) E.ev[0] = 0;
}

/* ------------------------------------------------------------------ reverb (Freeverb-style: 4 combs + 2 all-passes per side)
   NSOUND_REVERB 0 off, 1 cabin (small, dry), 2 room, 3 hall. Kept subtle: the real cabin adds its own. */
#define RVN 2048
static struct { float cb[2][4][RVN], ab[2][2][RVN]; int ci[2][4], ai[2][2], cl[2][4], al[2][2]; double cf[2][4]; int size; } RV;
static void rv_setup(int size){
  static const int CL[4] = { 1116, 1188, 1277, 1356 }, AL[2] = { 556, 441 };
  static const double SC[4] = { 0, 0.40, 0.62, 1.0 };
  if (size == RV.size) return; memset(&RV, 0, sizeof RV); RV.size = size; if (!size) return;
  for (int ch = 0; ch < 2; ch++){
    for (int k = 0; k < 4; k++){ RV.cl[ch][k] = (int)((CL[k] + ch * 23) * 48.0 / 44.1 * SC[size]); if (RV.cl[ch][k] >= RVN) RV.cl[ch][k] = RVN - 1; }
    for (int k = 0; k < 2; k++){ RV.al[ch][k] = (int)((AL[k] + ch * 23) * 48.0 / 44.1 * (0.5 + 0.5 * SC[size])); if (RV.al[ch][k] >= RVN) RV.al[ch][k] = RVN - 1; } } }
static void reverb(double *L, double *R){
  static const double FB[4] = { 0, 0.62, 0.74, 0.84 }, WET[4] = { 0, 0.08, 0.09, 0.10 }, DAMP = 0.35;
  int sz = S.reverb; double wet = WET[sz];
  if (E.p && E.p->synth && sz > 0){ sz = 3; wet = 0.30; }                    /* Electric+: always the big hall (unless reverb is off) */
  rv_setup(sz); if (!RV.size) return;
  double in = (*L + *R) * 0.5 * 0.3, out[2];
  for (int ch = 0; ch < 2; ch++){
    double o = 0;
    for (int k = 0; k < 4; k++){ float *b = RV.cb[ch][k]; int i = RV.ci[ch][k]; double y = b[i];
      RV.cf[ch][k] = y * (1 - DAMP) + RV.cf[ch][k] * DAMP; b[i] = (float)(in + RV.cf[ch][k] * FB[RV.size]);
      if (++i >= RV.cl[ch][k]) i = 0; RV.ci[ch][k] = i; o += y; }
    for (int k = 0; k < 2; k++){ float *b = RV.ab[ch][k]; int i = RV.ai[ch][k]; double bo = b[i];
      b[i] = (float)(o + bo * 0.5); o = bo - o; if (++i >= RV.al[ch][k]) i = 0; RV.ai[ch][k] = i; }
    out[ch] = o; }
  *L += wet * out[0]; *R += wet * out[1]; }

/* one stereo sample */
static void sample(double *oL, double *oR){
  const prof_t *p = E.p; double L = 0, R = 0;
  if (p->synth){
    /* Electric+ v3 (on-car: "more spaceshippy, godly, heavenly, futuristic; it's a buzz hum now"): a slowly shimmering chord
       pad (root, fifth, octaves, a high major third), every partial a detuned pair spread left/right, each breathing on its own slow
       LFO; a low hover hum at rest; pitch glides up with speed and bends up under thrust; a band-passed "warp" whoosh on acceleration;
       sparkle on regen; a big hall reverb (see reverb()). */
    static const double RAT[8] = { 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 5.04, 6.0 }, LR[8] = { 0.031, 0.047, 0.071, 0.089, 0.13, 0.17, 0.23, 0.29 };
    double br = clampd(0.25 + 0.6 * fabs(E.load) + E.spd / 150.0 + 0.5 * E.ovr, 0, 1);
    double ft = 55.0 * pow(2.0, E.spd / 70.0) * pow(2.0, (1.5 * clampd(E.load, 0, 1) - 0.6 * E.ovr) / 12.0);
    if (E.evf <= 0) E.evf = ft; E.evf += (ft - E.evf) * (1.0 / (0.25 * SR));
    double AM[8] = { 0.55, 1.0, 0.55, 0.42, 0.24 * (0.3 + br), 0.17 * br, 0.10 * br, 0.07 * br };
    double vl = 0, vr = 0;
    for (int k = 0; k < 8; k++){
      E.evlfo[k] += LR[k] / SR; if (E.evlfo[k] >= 1) E.evlfo[k] -= 1;
      double a = AM[k] * (0.75 + 0.25 * fsin(E.evlfo[k]));
      double f = E.evf * RAT[k], d = 1.0 + 0.0029 * (k + 1) / 4.0;          /* ~5 cents detune, wider up high */
      E.evph[2*k] += f * d / SR; if (E.evph[2*k] >= 1) E.evph[2*k] -= 1;
      E.evph[2*k+1] += f / d / SR; if (E.evph[2*k+1] >= 1) E.evph[2*k+1] -= 1;
      double o1 = fsin(E.evph[2*k]), o2 = fsin(E.evph[2*k+1]);
      vl += a * (0.7 * o1 + 0.3 * o2); vr += a * (0.3 * o1 + 0.7 * o2); }
    vl /= 3.2; vr /= 3.2;
    /* regen sparkle: two high partials with a 7 Hz shimmer */
    if (E.ovr > 0.05){ E.theta_w += E.evf * 8.0 / SR; if (E.theta_w >= 1) E.theta_w -= 1; E.sph[0] += 7.0 / SR; if (E.sph[0] >= 1) E.sph[0] -= 1;
      double sp = 0.06 * E.ovr * (0.5 + 0.5 * fsin(E.sph[0])) * fsin(E.theta_w); vl += sp; vr -= sp * 0.6; }
    double a = 0.35 + 0.65 * clampd(fabs(E.load) + 0.6 * E.ovr + E.spd / 200.0, 0, 1);
    L = bq(&E.syL, vl * a); R = bq(&E.syR, vr * a);
    /* warp: air rushing past, only under thrust */
    if (E.load > 0.05){ double w = 0.10 * E.load; L += w * bq(&E.ewL, nz()); R += w * bq(&E.ewR, nz()); }
  } else {
    /* crank: each firing starts a smooth exhaust "blowdown" pulse (raised cosine, ~1/3 of the firing gap wide) with combustion
       noise and cycle-to-cycle scatter; sharp clicks made v1 sound generated and buzzy */
    double dth = E.rpm / 60.0 * 360.0 / SR;
    E.to_next -= dth;
    while (E.to_next <= 0){
      int c = E.cyl; double A = p->amp[c] * (0.35 + 0.65 * E.load) * (1 + p->rough * nz() * 0.6);
      if (E.thr < 0.04 && E.blip <= 0) A *= 0.5;                                /* closed throttle: softer, burbly */
      if (E.cut > 0) A *= 0.06;                                                 /* shift / limiter cut */
      if (E.st_mode == 2 && E.startup > 0.45) A *= 0.25;                        /* cranking */
      if (!E.engine_on) A *= (0.4 + 0.6 * E.shut / 1.3) * (1 + 0.6 * nz());     /* winding down: weaker, uneven last firings */
      E.cyl = (c + 1) % p->ncyl;
      double gap = p->fire[E.cyl] - p->fire[c]; if (gap <= 0) gap += p->cycle;
      double gap_s = gap / 360.0 * 60.0 / fmax(E.rpm, 200);                     /* seconds to the next firing */
      E.pw_n = clampd(p->pw * gap_s * SR, 0.0006 * SR, 0.014 * SR); E.pw_k = 0; E.pa = A; E.pnz = p->rough; E.pulse_pan = p->pan[c];
      /* overrun crackle: some firings "misfire" into the hot exhaust */
      static const double CR_RPM[3] = { 1500, 1300, 1100 };
      if (S.pops && (E.ovr > 0.08 || E.crackle_t > 0) && E.rpm > CR_RPM[S.lift]){
        double pr = (S.pops == 3 ? 0.35 : (S.pops == 2 ? 0.22 : 0.10)) * p->crackle * (E.crackle_t > 0 ? (S.pops == 1 ? 1.0 : (S.pops == 2 ? 1.6 : 2.0)) : 1.0) * fmax(E.ovr, E.crackle_t > 0 ? (S.pops == 1 ? 0.4 : 0.7) : 0);
        if (rnd() < pr) bang(0.4 + 0.6 * rnd()); }
      E.to_next += gap * (1 + p->jitter * nz());
    }
    double ex = 0;
    if (E.pw_k < E.pw_n){ double ph = E.pw_k / E.pw_n, sv = sin(M_PI * ph); ex = E.pa * (sv * sv + E.pnz * nz() * sv * 0.8); E.pw_k += 1; }
    double eL = ex * (1 - E.pulse_pan), eR = ex * (1 + E.pulse_pan);
    /* exhaust pipe: delay line with damped feedback = the pipe's natural resonances (spacing 343/2L Hz) */
    double yL = eL, yR = eR;
    if (E.dL > 0){
      double dL = E.dlL[(E.wi - E.dL) & 4095], dR = E.dlR[(E.wi - E.dR) & 4095];
      E.wgL += 0.45 * (dL - E.wgL); E.wgR += 0.45 * (dR - E.wgR);              /* wall losses: low-pass in the loop */
      yL = eL + p->fb * E.wgL; yR = eR + p->fb * E.wgR;
      E.dlL[E.wi & 4095] = (float)yL; E.dlR[E.wi & 4095] = (float)yR; E.wi++; }
    /* muffler + bass: low-pass opened by load/rpm, plus a low-shelf (+8 dB below ~140 Hz) */
    yL = bq(&E.mufL, yL); yR = bq(&E.mufR, yR);
    yL += 1.5 * bq(&E.shL, yL); yR += 1.5 * bq(&E.shR, yR);
    /* firing-order "weight" (the interior boom) + half-order burble for uneven engines */
    double ford = E.rpm / 60.0 * (p->ncyl * 360.0 / p->cycle);                /* firings per second */
    E.ord_ph += ford / SR; if (E.ord_ph >= 1) E.ord_ph -= 1; E.half_ph += 0.5 * ford / SR; if (E.half_ph >= 1) E.half_ph -= 1;
    double wa = (E.st_mode == 2 && E.startup > 0.45 ? 0.2 : 1.0) * (0.4 + 0.6 * E.load) * (E.cut > 0 ? 0.3 : 1.0);
    E.o2_ph += E.rpm / 30.0 / SR; if (E.o2_ph >= 1) E.o2_ph -= 1;                /* 2nd engine order: crank weight (5+ cyl) */
    double deep = p->ncyl >= 5 ? (p->ncyl >= 8 ? 0.9 : 0.6) * p->sub : 0;
    double wt = wa * 0.35 * (p->sub * sin(2 * M_PI * E.ord_ph) + p->half * sin(2 * M_PI * E.half_ph + 0.6) + deep * sin(2 * M_PI * E.o2_ph + 1.1));
    L = yL + wt; R = yR + wt;
    L = bq(&E.tL, L); R = bq(&E.tR, R);
    /* intake roar */
    double ia = p->intake * 0.05 * E.load * E.load * clampd(E.rpm / p->redline, 0, 1);   /* v2: only at high load, quieter */
    if (ia > 0.0005){ L += ia * bq(&E.inL, nz()); R += ia * bq(&E.inR, nz()); }
    /* turbo whistle + blow-off */
    if (p->turbo > 0 && E.spool > 0.05){ E.theta_w += (2400 + 6500 * E.spool) / SR; if (E.theta_w >= 1) E.theta_w -= 1;
      double w = p->turbo * 0.004 * E.spool * E.spool * E.spool * sin(2 * M_PI * E.theta_w); L += w; R += w; }   /* v2: a hint */
    if (E.bov > 0.002){ double b = E.bov * 0.25 * bq(&E.bovf, nz()); L += b; R += b; E.bov *= exp(-1.0 / (0.30 * SR)); }
    /* supercharger / gear whine */
    if (p->whine > 0){ E.sph[0] += E.rpm / 60.0 * 3.6 / SR; if (E.sph[0] >= 1) E.sph[0] -= 1;
      double w = p->whine * 0.008 * (0.2 + 0.8 * E.load) * clampd(E.rpm / p->redline, 0, 1) * sin(2 * M_PI * E.sph[0]); L += w; R += w; }
    /* reverse (gear selector R): straight-cut gear whine rising with speed */
    if (E.prnd == 2 && E.spd > 0.3){ E.rev_ph += (280 + 70 * E.spd) / SR; if (E.rev_ph >= 1) E.rev_ph -= 1;
      double w = 0.035 * clampd(E.spd / 4.0, 0, 1) * (fsin(E.rev_ph) + 0.3 * fsin(fmod(E.rev_ph * 2, 1.0))); L += w; R += w; }
  }
  /* bangs */
  if (E.bang > 0.002 || E.thump > 0.002 || E.pop > 0.002){
    double n = nz(), cL = E.bang * bq(&E.crL, n), cR = E.bang * bq(&E.crR, n); E.bang *= exp(-1.0 / (0.022 * SR));   /* snap */
    E.pop_ph += E.pop_f / SR; if (E.pop_ph >= 1) E.pop_ph -= 1; double b = E.pop * fsin(E.pop_ph); E.pop *= exp(-1.0 / (0.045 * SR));   /* pop body */
    E.thump_ph += E.thump_f / SR; if (E.thump_ph >= 1) E.thump_ph -= 1; double t = E.thump * fsin(E.thump_ph); E.thump *= exp(-1.0 / (0.08 * SR));   /* thump */
    double g = 2.4 * S.popvol / 100.0; /* v3.2: own volume NSOUND_POPVOL (on-car: "pops too loud"; 40 % default) */
    L += (2.2 * cL + 0.8 * b + t) * (1 - E.bang_pan) * g; R += (2.2 * cR + 0.8 * b + t) * (1 + E.bang_pan) * g; }
  /* starter whirr while cranking */
  if (E.st_mode == 2 && E.startup > 0.45){ E.sph[3] += 190.0 / SR; if (E.sph[3] >= 1) E.sph[3] -= 1;
    double w = 0.04 * (0.6 + 0.4 * sin(2 * M_PI * 11 * E.startup)) * (2 * E.sph[3] - 1); L += w; R += w; }
  reverb(&L, &R);
  /* DC block + master + soft limiter (ceiling 0.7 = -3 dBFS before volume) */
  E.dcL = L - E.dcxL + 0.995 * E.dcL; E.dcxL = L; E.dcR = R - E.dcxR + 0.995 * E.dcR; E.dcxR = R;
  if (g_cal){ *oL = E.dcL; *oR = E.dcR; return; }
  E.master += (E.mtgt - E.master) * (1.0 / (0.05 * SR));
  /* v3 output: peak limiter (instant attack, 120 ms release) to 0.97, then a soft knee above 0.85 (ceiling ~0.95 = -0.5 dBFS;
     v2 was a tanh to 0.7 = -3 dBFS and quiet) */
  double yL = E.dcL * E.master, yR = E.dcR * E.master, pkk = fmax(fabs(yL), fabs(yR));
  if (pkk * E.lim > 0.97) E.lim = 0.97 / pkk; else E.lim += (1.0 - E.lim) * (1.0 / (0.12 * SR));
  yL *= E.lim; yR *= E.lim;
  *oL = fabs(yL) <= 0.85 ? yL : copysign(0.85 + 0.13 * tanh((fabs(yL) - 0.85) / 0.13), yL);
  *oR = fabs(yR) <= 0.85 ? yR : copysign(0.85 + 0.13 * tanh((fabs(yR) - 0.85) / 0.13), yR);
  double a = fabs(*oL) > fabs(*oR) ? fabs(*oL) : fabs(*oR); if (a > E.pk) E.pk = a;
}

/* calibrate each profile: RMS at 4500 rpm, 80 % load -> pnorm so all profiles sit at about the same loudness */
/* per-profile trim so the 40 s demo has about the same RMS for every profile (measured : rms 0.079 .088 .078
   .079 .135 .112 .101 .106 at volume 50 -> target 0.085; the steady-state point above misses pops, whine, synth width) */
static const double trim[NPROF] = { 0.917, 0.74, 0.901, 0.768, 0.799, 0.633, 1.353, 0.93 }; /* v2; Electric+ v3 voice */
static void calibrate(void){
  set_t keep = S; S.pops = 0; if (!sintab[STN/4]) for (int k = 0; k <= STN; k++) sintab[k] = (float)sin(2 * M_PI * k / STN);
  for (int i = 0; i < NPROF; i++){
    memset(&E, 0, sizeof E); engine_init(i); E.engine_on = 1; E.off_fade = 1; E.master = 1; E.mtgt = 1; pnorm[i] = 1;
    in_t in = { .spd = P[i].synth ? 80 : 4500.0 / E.gk[1], .tq = 0.8 * TQMAX, .ap = (int)(0.8 * AP_FULL), .brk = 0, .rgl = -1, .prnd = -1, .fresh = 1 };
    E.gear = 2; E.spd = in.spd; E.rpm = P[i].synth ? in.spd * 82 : 4500; E.hold = 99;
    double s2 = 0; long n = 0;
    for (int b = 0; b < SR / BLK; b++){ control(&in, (double)BLK / SR); E.master = 1; E.mtgt = 1;
      for (int k = 0; k < BLK; k++){ double l, r; g_cal = 1; sample(&l, &r); g_cal = 0; if (b > 40){ s2 += l * l; n++; } } }
    double rms = n ? sqrt(s2 / n) : 1; pnorm[i] = (rms > 1e-6 ? 0.30 / rms : 1) * trim[i];  /* ~ -10 dBFS RMS at full volume */
  }
  S = keep; }

/* ------------------------------------------------------------------ demo scenario (parked listening / audio-path test) */
static double demo_len(void){ return 40.0; }
static void demo_input(double t, in_t *in){
  memset(in, 0, sizeof *in); in->fresh = 1; in->rgl = 1; in->brk = 0; in->prnd = t < 8 ? 1 : 0;   /* P while revving, D from 8 s */
  /* 0-4 idle (start-up at 0) | 4-8 two revs in neutral | 8-23 full-throttle run to ~125 km/h | 23-26 lift: crackle |
     26-27.4 left paddle held (3 downshifts) | 27.4-33 braking to 15 km/h (auto downshifts) | 33-36 pull away | 36-40 idle */
  if (t < 4) return;
  if (t < 8){ double u = fmod(t - 4, 2.0); in->ap = u < 0.5 ? (int)(AP_FULL * 0.85) : 0; return; }
  static double v; static double tl = -1; if (t < tl) v = 0; double dt = tl < 0 ? 0 : t - tl; tl = t;
  if (t < 23){ in->ap = (int)AP_FULL; in->tq = TQMAX * (v < 60 ? 1.0 : 0.85); v += dt * (v < 60 ? 6.2 : 3.4); }
  else if (t < 26){ in->ap = 0; in->tq = -45; v -= dt * 1.5; }
  else if (t < 27.4){ in->ap = 0; in->tq = -80; v -= dt * 2.5; in->rgl = t < 26.2 ? 1 : (t < 26.6 ? 2 : (t < 27.0 ? 3 : 4)); }  /* left paddle held */
  else if (t < 33){ in->ap = 0; in->brk = 1; in->tq = -95; in->rgl = 4; v -= dt * (v > 15 ? 14 : 0); }
  else if (t < 36){ in->ap = (int)(AP_FULL * 0.5); in->tq = 70; v += dt * 3.0; in->rgl = 4; }
  else { in->ap = 0; in->tq = -10; v -= dt * 12; in->rgl = 4; }
  if (v < 0) v = 0; in->spd = v; }

/* ------------------------------------------------------------------ output */
static int out_fd = 1; static volatile sig_atomic_t stop_req;
static void on_term(int s){ (void)s; stop_req = 1; }
static int put_block(int16_t *buf, int frames){
  const char *b = (const char *)buf; size_t n = (size_t)frames * 4;
  while (n){ ssize_t w = write(out_fd, b, n); if (w < 0){ if (errno == EINTR) continue; return -1; } b += w; n -= w; }
  return 0; }
static void write_status(const in_t *in, const char *st, double in_age){
  if (!strcmp(p_status, "-")) return;
  char tmp[256]; snprintf(tmp, sizeof tmp, "%s.tmp", p_status); FILE *o = fopen(tmp, "w"); if (!o) return;
  struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts);
  fprintf(o, "{\"T\":%ld,\"st\":\"%s\",\"pf\":\"%s\",\"pi\":%d,\"rpm\":%.0f,\"g\":%d,\"ng\":%d,\"red\":%.0f,\"ld\":%.2f,\"ov\":%.2f,\"thr\":%.2f,"
             "\"spd\":%.1f,\"tq\":%.1f,\"ap\":%d,\"brk\":%d,\"rgl\":%d,\"hold\":%.1f,\"vol\":%d,\"fly\":%d,\"rv\":%d,\"pops\":%d,\"pk\":%.2f,\"nshift\":%ld,\"npop\":%ld,"
             "\"in_age\":%.1f,\"on\":%d,\"prnd\":%d,\"start\":%d,\"lift\":%d,\"ev\":\"%s\"}\n",
          (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000, st, E.p->name, E.pi, E.rpm, E.p->synth ? 0 : (E.neutral ? 0 : E.gear), E.p->ngear, E.p->redline,
          E.load, E.ovr, E.thr, E.spd, E.tq, in->ap, E.brk, in->rgl, E.hold > 0 ? E.hold : 0, S.vol, S.fly, S.reverb, S.pops, E.pk, E.nshift, E.npop,
          in_age, E.engine_on, E.prnd, S.start, S.lift, E.ev);
  fclose(o); rename(tmp, p_status); E.pk = 0; }

/* real-time loop: live feed / demo / tone */
static int realtime(int mode, double secs){            /* mode 0 live, 1 demo, 2 tone */
  signal(SIGTERM, on_term); signal(SIGINT, on_term); signal(SIGHUP, on_term); signal(SIGPIPE, SIG_IGN);
  fcntl(out_fd, 1031 /* F_SETPIPE_SZ */, 4096);          /* small pipe -> ~20 ms of latency instead of ~340 ms */
  read_settings(); calibrate(); memset(&E, 0, sizeof E); engine_init(S.prof); E.engine_on = 1; E.rgl_prev = -1; E.prnd_prev = -1; E.prnd = -1; engine_wake(0);
  g_logev = 1; double nsum = 0;
  fprintf(stderr, "ndg_nsound %s: profile %d %s vol %d pops %d shifts %d paddle %d fly %d idle_s %d maxkmh %d\n",
          mode == 0 ? "run" : (mode == 1 ? "demo" : "tone"), S.prof, P[S.prof].name, S.vol, S.pops, S.shifts, S.paddle, S.fly, S.idle_s, S.maxkmh);
  int16_t buf[BLK * 2]; in_t in = { .ap = -1, .brk = -1, .rgl = -1, .prnd = -1 }; double T = -1, lastT = -1, lastTchg = now_s(), t0 = now_s();
  double nset = 0, nstat = 0, nin = 0; long nblk = 0; double fade_out = -1; int last = 0;   /* fade_out >= 0: stopping */
  for (;;){
    double t = (double)nblk * BLK / SR;
    if (t >= nset){ int op = S.prof; read_settings(); if (S.prof != op){ double r = E.rpm; int g = E.gear; engine_init(S.prof); E.rpm = r; E.gear = g; if (E.gear > E.p->ngear) E.gear = E.p->ngear; ev("profile"); } nset = t + 0.5; }
    if (mode == 0 && t >= nin){ in_t x = in; if (read_fast(&x, &T)){ in = x; if (T != lastT){ lastT = T; lastTchg = now_s(); } } nin = t + 0.02;
      in.fresh = now_s() - lastTchg < 1.5; }
    if (mode == 1) demo_input(t, &in);
    if (mode == 2){ in.fresh = 0; }
    if (fade_out < 0 && (stop_req || (mode != 0 && secs > 0 && t >= secs))){
      if (mode == 2) fade_out = 0.3;                                        /* tone: quick fade */
      else { E.stopping = 1; if (E.engine_on){ E.engine_on = 0; E.shut = 1.3; ev("stop: winding down"); } fade_out = E.shut + 0.6; }  /* + reverb tail */
    }
    control(&in, (double)BLK / SR);
    if (fade_out >= 0){ if (mode == 2 || fade_out < 0.15) E.mtgt = 0; fade_out -= (double)BLK / SR; if (fade_out < 0) last = 1; }
    for (int k = 0; k < BLK; k++){
      double l, r;
      if (mode == 2){ double ph = t + (double)k / SR; int beep = fmod(ph, 1.0) < 0.35;
        double f = fmod(ph, 2.0) < 1.0 ? 880 : 1320, env = beep ? sin(M_PI * fmod(ph, 1.0) / 0.35) : 0;
        l = r = 0.1 * env * sin(2 * M_PI * f * ph) * (fade_out >= 0 ? clampd(fade_out / 0.3, 0, 1) : (last ? 0 : 1)); }
      else sample(&l, &r);
      buf[2*k] = (int16_t)lrint(clampd(l, -1, 1) * 32767); buf[2*k+1] = (int16_t)lrint(clampd(r, -1, 1) * 32767); }
    if (put_block(buf, BLK) < 0) return 3;                 /* aplay gone */
    nblk++;
    if (t >= nsum){ nsum = t + 10; time_t tt = time(NULL); struct tm tm; localtime_r(&tt, &tm);
      fprintf(stderr, "%02d:%02d:%02d sum: st %s fresh %d in_age %.1f | spd %.1f ap %d brk %d rgl %d tq %.1f | rpm %.0f gear %d load %.2f ovr %.2f on %d | prof %d vol %d fly %d | pops %ld shifts %ld\n",
              tm.tm_hour, tm.tm_min, tm.tm_sec, mode ? "demo/tone" : (!in.fresh ? "no-data" : (E.engine_on ? "run" : "auto-stop")), in.fresh, now_s() - lastTchg,
              in.spd, in.ap, in.brk, in.rgl, in.tq, E.rpm, E.gear, E.load, E.ovr, E.engine_on, S.prof, S.vol, S.fly, E.npop, E.nshift); }
    if (t >= nstat){ write_status(&in, mode == 1 ? "demo" : (mode == 2 ? "tone" : (!in.fresh ? "no-data" : (E.engine_on ? "run" : "auto-stop"))), now_s() - lastTchg); nstat = t + 0.2; }
    if (last) break;
    double ahead = t - (now_s() - t0); if (ahead > 0.15) usleep((useconds_t)((ahead - 0.1) * 1e6));   /* /dev/null etc. */
  }
  if (strcmp(p_status, "-")){ FILE *o = fopen(p_status, "w"); if (o){ fprintf(o, "{\"T\":0,\"st\":\"stopped\",\"pf\":\"%s\",\"pi\":%d}\n", E.p->name, E.pi); fclose(o); } }
  return 0; }

/* ------------------------------------------------------------------ offline render */
static void wav_hdr(FILE *o, uint32_t frames){
  uint32_t db = frames * 4, v; uint16_t s;
  fwrite("RIFF", 1, 4, o); v = 36 + db; fwrite(&v, 4, 1, o); fwrite("WAVEfmt ", 1, 8, o); v = 16; fwrite(&v, 4, 1, o);
  s = 1; fwrite(&s, 2, 1, o); s = 2; fwrite(&s, 2, 1, o); v = SR; fwrite(&v, 4, 1, o); v = SR * 4; fwrite(&v, 4, 1, o);
  s = 4; fwrite(&s, 2, 1, o); s = 16; fwrite(&s, 2, 1, o); fwrite("data", 1, 4, o); fwrite(&db, 4, 1, o); }
static int render(const char *src, const char *dst, int prof){
  FILE *o = fopen(dst, "wb"); if (!o){ perror(dst); return 1; }
  read_settings(); if (prof >= 0) S.prof = prof;
  if (getenv("NSOUND_POPS")) S.pops = atoi(getenv("NSOUND_POPS")); if (getenv("NSOUND_VOL")) S.vol = atoi(getenv("NSOUND_VOL"));
  if (getenv("NSOUND_SHIFTS")) S.shifts = atoi(getenv("NSOUND_SHIFTS")); if (getenv("NSOUND_IDLE_S")) S.idle_s = atoi(getenv("NSOUND_IDLE_S"));
  if (getenv("NSOUND_START")) S.start = atoi(getenv("NSOUND_START")); if (getenv("NSOUND_PRND")) S.prnd = atoi(getenv("NSOUND_PRND"));
  if (getenv("NSOUND_LIFT")) S.lift = atoi(getenv("NSOUND_LIFT")); if (getenv("NSOUND_REVERB")) S.reverb = atoi(getenv("NSOUND_REVERB"));
  calibrate(); memset(&E, 0, sizeof E); engine_init(S.prof); E.engine_on = 1; E.rgl_prev = -1; E.prnd_prev = -1; E.prnd = -1; engine_wake(0);
  int demo = !strcmp(src, "demo"); FILE *tr = demo ? NULL : fopen(src, "r");
  if (!demo && !tr){ perror(src); fclose(o); return 1; }
  wav_hdr(o, 0); uint32_t frames = 0; int16_t buf[BLK * 2]; in_t in = { .ap = -1, .brk = -1, .rgl = -1, .prnd = -1, .fresh = 1 };
  char line[256]; double nt = -1; in_t nx = in; long nblk = 0; double peak = 0, s2 = 0;
  FILE *sl = getenv("NS_RENDER_LOG") ? fopen(getenv("NS_RENDER_LOG"), "w") : NULL;
  for (;;){
    double t = (double)nblk * BLK / SR;
    if (demo){ if (t >= demo_len()) break; demo_input(t, &in); }
    else {
      while (nt < 0 || nt <= t * 1000){
        if (nt >= 0) in = nx;
        if (!fgets(line, sizeof line, tr)){ nt = -2; break; }
        if (line[0] == '#') continue;
        double tm; nx = in; nx.fresh = 1;
        nx.prnd = -1; if (sscanf(line, "%lf %lf %lf %lf %d %d %d %lf %d", &tm, &nx.spd, &nx.tq, &nx.mkw, &nx.rgl, &nx.ap, &nx.brk, &nx.lon, &nx.prnd) < 8) continue;
        nt = tm; }
      if (nt == -2) break; }
    control(&in, (double)BLK / SR);
    for (int k = 0; k < BLK; k++){ double l, r; sample(&l, &r);
      if (fabs(l) > peak) peak = fabs(l); s2 += l * l;
      buf[2*k] = (int16_t)lrint(clampd(l, -1, 1) * 32767); buf[2*k+1] = (int16_t)lrint(clampd(r, -1, 1) * 32767); }
    fwrite(buf, 4, BLK, o); frames += BLK;
    if (sl && nblk % 20 == 0) fprintf(sl, "%.2f\t%.1f\t%.0f\t%d\t%.2f\t%.2f\t%s\n", t, E.spd, E.rpm, E.gear, E.load, E.ovr, E.ev);
    nblk++; }
  fseek(o, 0, SEEK_SET); wav_hdr(o, frames); fclose(o); if (tr) fclose(tr); if (sl) fclose(sl);
  fprintf(stderr, "rendered %s: %.1f s, profile %d %s, peak %.3f, rms %.3f, shifts %ld, pops %ld\n", dst, frames / (double)SR, S.prof, P[S.prof].name,
          peak, frames ? sqrt(s2 / frames) : 0, E.nshift, E.npop);
  return 0; }

int main(int argc, char **argv){
  if (getenv("NS_FAST")) p_fast = getenv("NS_FAST");
  if (getenv("NS_STATUS")) p_status = getenv("NS_STATUS");
  if (getenv("NS_SETTINGS")) p_set = getenv("NS_SETTINGS");
  if (getenv("NS_CHOICES")) p_choices = getenv("NS_CHOICES");
  else if (argc >= 2 && !strcmp(argv[1], "render")) p_choices = NULL;     /* offline renders never read the host's tap dir */
  if (!(argc >= 2 && !strcmp(argv[1], "render"))) rs ^= (uint32_t)getpid() * 2654435761u;   /* renders are reproducible */
  if (argc >= 2 && !strcmp(argv[1], "list")){ for (int i = 0; i < NPROF; i++) printf("%d\t%s\t%s\n", i, P[i].name, P[i].desc); return 0; }
  if (argc >= 2 && !strcmp(argv[1], "run")) return realtime(0, 0);
  if (argc >= 2 && !strcmp(argv[1], "demo")) return realtime(1, argc >= 3 ? atof(argv[2]) : demo_len());
  if (argc >= 2 && !strcmp(argv[1], "tone")) return realtime(2, argc >= 3 ? atof(argv[2]) : 4);
  if (argc >= 4 && !strcmp(argv[1], "render")) return render(argv[2], argv[3], argc >= 5 ? atoi(argv[4]) : -1);
  fprintf(stderr, "usage: %s run | demo [secs] | tone [secs] | render <trace.tsv|demo> <out.wav> [profile] | list\n", argv[0]);
  return 2; }
