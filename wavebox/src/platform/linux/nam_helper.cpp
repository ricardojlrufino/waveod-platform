/* waveod-nam: NAM Full for wavebox-x32 (nam_shared.h), started by it.   waveod-nam SHARED-FILE CPU */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>
#include <fcntl.h>
#include <linux/futex.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#include "NAM/get_dsp.h"
#include "NAM/slimmable.h"
#include "nam_shared.h"

static void priority(int fifo)
{
    sched_param p = {};
    p.sched_priority = fifo;
    if (sched_setscheduler(0, fifo ? SCHED_FIFO : SCHED_OTHER, &p))
        perror("waveod-nam: priority");
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    int fd = open(argv[1], O_RDWR);
    void *map = fd < 0 ? MAP_FAILED : mmap(nullptr, sizeof(nam_shared), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        perror(argv[1]);
        return 1;
    }
    nam_shared *s = static_cast<nam_shared *>(map);
    cpu_set_t cpu;
    CPU_ZERO(&cpu);
    CPU_SET(std::atoi(argv[2]), &cpu);
    if (sched_setaffinity(0, sizeof cpu, &cpu))
        perror("waveod-nam: cpu");
    if (mlockall(MCL_CURRENT | MCL_FUTURE))
        perror("waveod-nam: mlockall");

    std::unique_ptr<nam::DSP> dsp;
    std::vector<NAM_SAMPLE> in(NAM_SHARED_FRAMES), out(NAM_SHARED_FRAMES);
    uint32_t loaded = 0, seen = __atomic_load_n(&s->sent, __ATOMIC_ACQUIRE);
    priority(70);
    for (;;) {
        uint32_t want = __atomic_load_n(&s->want, __ATOMIC_ACQUIRE);
        if (want != loaded) {
            char path[sizeof s->path];
            std::memcpy(path, s->path, sizeof path);
            path[sizeof path - 1] = 0;
            priority(0);                        /* loading takes long: not real time */
            dsp.reset();
            try {
                dsp = nam::get_dsp(std::filesystem::path(path));
                if (auto *m = dynamic_cast<nam::SlimmableModel *>(dsp.get()))
                    m->SetSlimmableSize(1.0);
                if (dsp)
                    dsp->Reset(48000.0, NAM_SHARED_FRAMES);
            } catch (const std::exception &e) {
                std::fprintf(stderr, "waveod-nam %s: %s\n", path, e.what());
                dsp.reset();
            }
            priority(70);
            loaded = want;
            if (dsp)
                __atomic_store_n(&s->ready, want, __ATOMIC_RELEASE);
        }
        uint32_t sent = __atomic_load_n(&s->sent, __ATOMIC_ACQUIRE);
        if (sent == seen) {
            timespec wait = { 0, 100000000 };
            syscall(SYS_futex, &s->sent, FUTEX_WAIT, seen, &wait, nullptr, 0);
            continue;
        }
        seen = sent;
        if (!dsp || __atomic_load_n(&s->want, __ATOMIC_ACQUIRE) != loaded)
            continue;
        for (int i = 0; i < NAM_SHARED_FRAMES; i++)
            in[i] = s->in[sent & 1][i];
        NAM_SAMPLE *pi = in.data(), *po = out.data();
        dsp->process(&pi, &po, NAM_SHARED_FRAMES);
        for (int i = 0; i < NAM_SHARED_FRAMES; i++)
            s->out[sent & 1][i] = static_cast<float>(out[i]);
        __atomic_store_n(&s->done, sent, __ATOMIC_RELEASE);
        syscall(SYS_futex, &s->done, FUTEX_WAKE, 1, nullptr, nullptr, 0);
    }
}
