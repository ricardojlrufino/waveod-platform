/* NeuralAmpModelerCore (MIT) behind C. */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif
void *nam_open(const char *path, double slim, int frames, double rate);     /* slim 0 = the small model (A2 Lite) */
void nam_run(void *h, const float *in, float *out, int n);
void nam_close(void *h);
double nam_loudness(void *h);                   /* dB; 1e9 when the file has none */
#ifdef __cplusplus
}
#endif
