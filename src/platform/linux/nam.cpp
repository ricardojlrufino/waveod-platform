/* See nam.h. */
#include <cstdio>
#include <memory>
#include <vector>

#include "NAM/get_dsp.h"
#include "NAM/slimmable.h"
#include "nam.h"

namespace {
struct Model {
    std::unique_ptr<nam::DSP> dsp;
    std::vector<NAM_SAMPLE> in, out;
};
}

extern "C" void *nam_open(const char *path, double slim, int frames, double rate)
{
    try {
        std::unique_ptr<Model> m(new Model);
        m->dsp = nam::get_dsp(std::filesystem::path(path));
        if (!m->dsp)
            return nullptr;
        if (auto *s = dynamic_cast<nam::SlimmableModel *>(m->dsp.get()))
            s->SetSlimmableSize(slim);
        m->dsp->Reset(rate, frames);            /* prewarm included */
        m->in.resize(frames);
        m->out.resize(frames);
        return m.release();
    } catch (const std::exception &e) {
        std::fprintf(stderr, "nam %s: %s\n", path, e.what());
        return nullptr;
    }
}

extern "C" void nam_run(void *h, const float *in, float *out, int n)
{
    Model *m = static_cast<Model *>(h);
    for (int i = 0; i < n; i++)
        m->in[i] = in[i];
    NAM_SAMPLE *pi = m->in.data(), *po = m->out.data();
    m->dsp->process(&pi, &po, n);
    for (int i = 0; i < n; i++)
        out[i] = static_cast<float>(m->out[i]);
}

extern "C" void nam_close(void *h) { delete static_cast<Model *>(h); }

extern "C" double nam_loudness(void *h)
{
    Model *m = static_cast<Model *>(h);
    return m->dsp->HasLoudness() ? m->dsp->GetLoudness() : 1e9;
}
