/*
 * ALSA bridge for DPF standalones on the Akai MPC (and similar Linux boards)
 * Copyright (C) 2026 CardinalMPC contributors
 *
 * Permission to use, copy, modify, and/or distribute this software for any purpose with
 * or without fee is hereby granted, provided that the above copyright notice and this
 * permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD
 * TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS. IN
 * NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL
 * DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER
 * IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN
 * CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

/*
 * Audio: one fixed ALSA playback device, opened without blocking (a busy device fails at once
 * instead of hanging), fed from a plain thread. No device probing: RtAudio's blocking probes hung
 * the MPC in the miRack port.
 * MIDI in: an ALSA sequencer client that connects to every MIDI source except the MPC's "Private"
 * port (its own buttons) and virtual ports, and to sources plugged in later.
 *
 * Environment variables:
 *  CARDINAL_MPC_AUDIO_DEVICE  ALSA device (default "plughw:0,0": the MPC's main outs)
 *  CARDINAL_MPC_SAMPLE_RATE   default 44100 (the MPC Live III refuses 48000)
 *  CARDINAL_MPC_BLOCK         frames per block (default 256)
 *  CARDINAL_MPC_RT            1 = run the audio thread with real-time priority 40, below the kernel's
 *                             interrupt threads (default off; not recommended, see run.sh)
 *  CARDINAL_MPC_MIDI          0 = no MIDI input (default on)
 *  CARDINAL_MPC_PAD_NOTES     raw = pass the MPC's pad notes as they come (default: pads in order,
 *                             pad 1 bottom left = note 37 up to pad 16 top right = note 52)
 */

#ifndef MPC_ALSA_BRIDGE_HPP_INCLUDED
#define MPC_ALSA_BRIDGE_HPP_INCLUDED

#include "NativeBridge.hpp"
#include "../../extra/ScopedDenormalDisable.hpp"

#include <alsa/asoundlib.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <unistd.h>

#if DISTRHO_PLUGIN_NUM_OUTPUTS == 0
# error MpcAlsaBridge needs audio outputs
#endif

struct MpcAlsaBridge : NativeBridge {
    snd_pcm_t* pcm;
    pthread_t audioThread;
    bool audioThreadRunning;
    volatile bool audioRun;
    volatile bool audioActive;
    float* interleaved;

    snd_seq_t* seq;
    int seqPort;
    int seqClient;
    pthread_t midiThread;
    bool midiThreadRunning;
    volatile bool midiRun;
    snd_midi_event_t* midiParser;

    // the MPC's own pads (its "Public" port): their notes are remapped to be in order
    int padClient;
    int padPort;
    bool padRemap;

    MpcAlsaBridge()
        : NativeBridge(),
          pcm(nullptr),
          audioThread(),
          audioThreadRunning(false),
          audioRun(false),
          audioActive(false),
          interleaved(nullptr),
          seq(nullptr),
          seqPort(-1),
          seqClient(-1),
          midiThread(),
          midiThreadRunning(false),
          midiRun(false),
          midiParser(nullptr),
          padClient(-1),
          padPort(-1),
          padRemap(true) {}

    static int envInt(const char* const name, const int fallback)
    {
        const char* const s = std::getenv(name);
        return (s != nullptr && *s != '\0') ? std::atoi(s) : fallback;
    }

    bool open(const char* const clientName) override
    {
        const char* device = std::getenv("CARDINAL_MPC_AUDIO_DEVICE");
        if (device == nullptr || *device == '\0')
            device = "plughw:0,0";

        const uint rate = static_cast<uint>(envInt("CARDINAL_MPC_SAMPLE_RATE", 44100));
        const uint frames = static_cast<uint>(envInt("CARDINAL_MPC_BLOCK", 256));

        int err = snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, SND_PCM_NONBLOCK);
        if (err < 0)
        {
            // Keep going without sound, so the app can still be used (and quit) normally
            d_stderr2("MPC audio: cannot open %s: %s; running without sound", device, snd_strerror(err));
            pcm = nullptr;
        }
        else
        {
            snd_pcm_nonblock(pcm, 0);
        }

        // three blocks of buffering first; retry with larger buffers if the device wants them
        uint latencyUs = static_cast<uint>(3.0 * frames / rate * 1e6);
        err = pcm != nullptr ? -1 : 0;
        for (int attempt = 0; attempt < 4 && err < 0; ++attempt, latencyUs *= 2)
        {
            err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_FLOAT_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                     DISTRHO_PLUGIN_NUM_OUTPUTS_2, rate, 1, latencyUs);
            if (err < 0)
                d_stderr("MPC audio: %u Hz with %u us buffer refused (%s)", rate, latencyUs, snd_strerror(err));
        }
        if (err < 0)
        {
            d_stderr2("MPC audio: cannot set %u Hz float on %s: %s; running without sound",
                      rate, device, snd_strerror(err));
            snd_pcm_close(pcm);
            pcm = nullptr;
        }

        if (pcm != nullptr)
        {
            snd_pcm_uframes_t alsaBuffer = 0, alsaPeriod = 0;
            snd_pcm_get_params(pcm, &alsaBuffer, &alsaPeriod);
            d_stdout("MPC audio: %s open, %u Hz, block %u, ALSA buffer %lu, period %lu",
                     device, rate, frames, (ulong)alsaBuffer, (ulong)alsaPeriod);
        }

        bufferSize = frames;
        sampleRate = rate;
        interleaved = new float[frames * DISTRHO_PLUGIN_NUM_OUTPUTS_2];

       #if DISTRHO_PLUGIN_WANT_MIDI_INPUT
        const bool wantMidi = envInt("CARDINAL_MPC_MIDI", 1) != 0 && openMidi(clientName);
       #else
        const bool wantMidi = false;
        (void)clientName;
       #endif

        allocBuffers(true, wantMidi);

       #if DISTRHO_PLUGIN_WANT_MIDI_INPUT
        if (wantMidi)
            startMidiThread(); // after allocBuffers: the thread writes into the MIDI buffers
       #endif

        audioRun = true;
        audioActive = false;
        if (pthread_create(&audioThread, nullptr, audioThreadFunc, this) == 0)
        {
            audioThreadRunning = true;
        }
        else
        {
            d_stderr2("MPC audio: cannot start the audio thread");
            close();
            return false;
        }

        return true;
    }

    bool close() override
    {
        audioActive = false;
        audioRun = false;

        if (audioThreadRunning)
        {
            pthread_join(audioThread, nullptr);
            audioThreadRunning = false;
        }

        closeMidi();

        if (pcm != nullptr)
        {
            snd_pcm_drop(pcm);
            snd_pcm_close(pcm);
            pcm = nullptr;
        }

        delete[] interleaved;
        interleaved = nullptr;

        freeBuffers();
        return true;
    }

    bool activate() override
    {
        audioActive = true;
        return true;
    }

    bool deactivate() override
    {
        audioActive = false;
        return true;
    }

    bool supportsAudioInput() const override
    {
        return false;
    }

    bool isAudioInputEnabled() const override
    {
        return false;
    }

    bool requestMIDI() override
    {
        return isMIDIEnabled();
    }

    // ----------------------------------------------------------------------------------------------------------------
    // audio

    static void* audioThreadFunc(void* const arg)
    {
        static_cast<MpcAlsaBridge*>(arg)->audioLoop();
        return nullptr;
    }

    void audioLoop()
    {
        if (envInt("CARDINAL_MPC_RT", 0) != 0)
        {
            sched_param param;
            std::memset(&param, 0, sizeof(param));
            // Below the kernel's interrupt threads (50 on PREEMPT_RT): above them, a busy audio thread
            // starved the touch screen driver on the MPC Live III and touches were lost.
            param.sched_priority = 40;
            if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) != 0)
                d_stderr("MPC audio: real-time priority refused, running at normal priority");
        }

        const uint frames = bufferSize;
        const uint numSamples = frames * DISTRHO_PLUGIN_NUM_OUTPUTS_2;
        const double blockTime = static_cast<double>(frames) / sampleRate;

        // diagnostics, logged at most every 10 s when something went wrong: blocks that took
        // longer to compute than they last (CPU overload), and ALSA underruns (sound gaps)
        uint statBlocks = 0, statSlow = 0, statXruns = 0;
        double statWorst = 0.0, statStart = now();

        while (audioRun)
        {
            if (audioActive && jackProcessCallback != nullptr)
            {
                const double t0 = now();

               #if DISTRHO_PLUGIN_NUM_INPUTS > 0
                for (uint i = 0; i < DISTRHO_PLUGIN_NUM_INPUTS; ++i)
                    std::memset(audioBuffers[i], 0, sizeof(float) * frames);
               #endif

                {
                    const ScopedDenormalDisable sdd;
                    jackProcessCallback(frames, jackProcessArg);
                }

                const double load = (now() - t0) / blockTime;
                ++statBlocks;
                if (load > 1.0)
                    ++statSlow;
                if (load > statWorst)
                    statWorst = load;

                for (uint i = 0; i < DISTRHO_PLUGIN_NUM_OUTPUTS_2; ++i)
                {
                    const float* const out = audioBuffers[DISTRHO_PLUGIN_NUM_INPUTS + i];
                    for (uint j = 0; j < frames; ++j)
                        interleaved[j * DISTRHO_PLUGIN_NUM_OUTPUTS_2 + i] = out[j];
                }
            }
            else
            {
                std::memset(interleaved, 0, sizeof(float) * numSamples);
            }

            if (pcm == nullptr)
            {
                // no device: keep time with a sleep instead
                usleep(static_cast<useconds_t>(1e6 * frames / sampleRate));
                continue;
            }

            snd_pcm_sframes_t n = snd_pcm_writei(pcm, interleaved, frames);
            if (n == -EPIPE)
                ++statXruns;
            if (n < 0)
            {
                n = snd_pcm_recover(pcm, static_cast<int>(n), 1);
                if (n < 0)
                {
                    d_stderr("MPC audio: write failed: %s", snd_strerror(static_cast<int>(n)));
                    usleep(50 * 1000);
                }
            }

            const double t = now();
            if (t - statStart >= 10.0)
            {
                if (statSlow != 0 || statXruns != 0)
                    d_stderr("MPC audio: last %.0f s: %u of %u blocks over time (CPU overload), %u underruns, "
                             "worst block %.0f%% of its time",
                             t - statStart, statSlow, statBlocks, statXruns, statWorst * 100.0);
                statBlocks = statSlow = statXruns = 0;
                statWorst = 0.0;
                statStart = t;
            }
        }
    }

    static double now()
    {
        timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
    }

    // ----------------------------------------------------------------------------------------------------------------
    // MIDI input (ALSA sequencer)

   #if DISTRHO_PLUGIN_WANT_MIDI_INPUT
    static bool shouldConnect(snd_seq_client_info_t* const cinfo, snd_seq_port_info_t* const pinfo, const int self)
    {
        const int client = snd_seq_port_info_get_client(pinfo);
        if (client == SND_SEQ_CLIENT_SYSTEM || client == self)
            return false;

        const uint caps = snd_seq_port_info_get_capability(pinfo);
        if ((caps & (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ)) != (SND_SEQ_PORT_CAP_READ | SND_SEQ_PORT_CAP_SUBS_READ))
            return false;
        if (caps & SND_SEQ_PORT_CAP_NO_EXPORT)
            return false;

        const uint type = snd_seq_port_info_get_type(pinfo);
        if ((type & SND_SEQ_PORT_TYPE_MIDI_GENERIC) == 0 && (type & SND_SEQ_PORT_TYPE_HARDWARE) == 0)
            return false;

        const char* const clientName = cinfo != nullptr ? snd_seq_client_info_get_name(cinfo) : "";
        const char* const portName = snd_seq_port_info_get_name(pinfo);

        // the MPC's own buttons, and ports of the (stopped) MPC software or "Midi Through"
        if (std::strstr(portName, "Private") != nullptr)
            return false;
        if (std::strstr(clientName, "Midi Through") != nullptr || std::strstr(clientName, "JUCE") != nullptr)
            return false;

        return true;
    }

    void connectSource(const int client, const int port, const char* const name, const char* const clientName)
    {
        if (snd_seq_connect_from(seq, seqPort, client, port) == 0)
            d_stdout("MPC MIDI: listening to %d:%d %s", client, port, name);

        if (std::strstr(clientName, "MPC") != nullptr && std::strstr(name, "Public") != nullptr)
        {
            padClient = client;
            padPort = port;
        }
    }

    // MPC Live III pads as they are wired (controller-mode MIDI map, mpc-sdk): note -> pad 1..16
    static int padNumber(const uint8_t note)
    {
        static const uint8_t notes[16] = {
            0x25, 0x24, 0x2A, 0x52, // row 1 (bottom): pads 1-4
            0x28, 0x26, 0x2E, 0x2C, // row 2: pads 5-8
            0x30, 0x2F, 0x2D, 0x2B, // row 3: pads 9-12
            0x31, 0x37, 0x33, 0x35, // row 4 (top): pads 13-16
        };
        for (int i = 0; i < 16; ++i)
            if (notes[i] == note)
                return i + 1;
        return 0;
    }

    // Returns false to drop the message
    bool fixPadMessage(uint8_t* const data, const long len)
    {
        if (len < 2 || (data[0] & 0x0F) != 9) // pads are on channel 10
            return true;

        const uint8_t status = data[0] & 0xF0;
        if (status == 0x90 || status == 0x80 || status == 0xA0)
        {
            if (const int pad = padNumber(data[1]))
                data[1] = static_cast<uint8_t>(36 + pad);
            return true;
        }

        // controllers 0 and 1 come with every pad hit (pad position); CC 1 would move the mod wheel
        if (status == 0xB0 && (data[1] == 0 || data[1] == 1))
            return false;

        return true;
    }

    void connectAllSources()
    {
        snd_seq_client_info_t* cinfo;
        snd_seq_port_info_t* pinfo;
        snd_seq_client_info_alloca(&cinfo);
        snd_seq_port_info_alloca(&pinfo);

        snd_seq_client_info_set_client(cinfo, -1);
        while (snd_seq_query_next_client(seq, cinfo) >= 0)
        {
            const int client = snd_seq_client_info_get_client(cinfo);
            snd_seq_port_info_set_client(pinfo, client);
            snd_seq_port_info_set_port(pinfo, -1);
            while (snd_seq_query_next_port(seq, pinfo) >= 0)
            {
                if (shouldConnect(cinfo, pinfo, seqClient))
                    connectSource(client, snd_seq_port_info_get_port(pinfo), snd_seq_port_info_get_name(pinfo),
                                  snd_seq_client_info_get_name(cinfo));
            }
        }
    }

    bool openMidi(const char* const clientName)
    {
        if (snd_seq_open(&seq, "default", SND_SEQ_OPEN_INPUT, SND_SEQ_NONBLOCK) < 0)
        {
            d_stderr("MPC MIDI: no ALSA sequencer");
            seq = nullptr;
            return false;
        }

        snd_seq_set_client_name(seq, clientName);
        seqClient = snd_seq_client_id(seq);
        seqPort = snd_seq_create_simple_port(seq, "in",
                                             SND_SEQ_PORT_CAP_WRITE | SND_SEQ_PORT_CAP_SUBS_WRITE,
                                             SND_SEQ_PORT_TYPE_MIDI_GENERIC | SND_SEQ_PORT_TYPE_APPLICATION);
        if (seqPort < 0 || snd_midi_event_new(256, &midiParser) < 0)
        {
            d_stderr("MPC MIDI: cannot create the input port");
            snd_seq_close(seq);
            seq = nullptr;
            return false;
        }
        snd_midi_event_no_status(midiParser, 1);

        if (const char* const pads = std::getenv("CARDINAL_MPC_PAD_NOTES"))
            padRemap = std::strcmp(pads, "raw") != 0;

        // hear about devices plugged in later
        snd_seq_connect_from(seq, seqPort, SND_SEQ_CLIENT_SYSTEM, SND_SEQ_PORT_SYSTEM_ANNOUNCE);
        connectAllSources();

        midiAvailable = true;
        return true;
    }

    void startMidiThread()
    {
        midiRun = true;
        if (pthread_create(&midiThread, nullptr, midiThreadFunc, this) == 0)
            midiThreadRunning = true;
    }

    static void* midiThreadFunc(void* const arg)
    {
        static_cast<MpcAlsaBridge*>(arg)->midiLoop();
        return nullptr;
    }

    void midiLoop()
    {
        const int npfd = snd_seq_poll_descriptors_count(seq, POLLIN);
        struct pollfd pfd[4];
        const int nfds = snd_seq_poll_descriptors(seq, pfd, npfd < 4 ? npfd : 4, POLLIN);

        uint8_t data[16];

        while (midiRun)
        {
            if (poll(pfd, nfds, 100) <= 0)
                continue;

            snd_seq_event_t* ev = nullptr;
            while (snd_seq_event_input(seq, &ev) >= 0 && ev != nullptr)
            {
                if (ev->type == SND_SEQ_EVENT_PORT_START)
                {
                    snd_seq_client_info_t* cinfo;
                    snd_seq_port_info_t* pinfo;
                    snd_seq_client_info_alloca(&cinfo);
                    snd_seq_port_info_alloca(&pinfo);
                    if (snd_seq_get_any_client_info(seq, ev->data.addr.client, cinfo) >= 0 &&
                        snd_seq_get_any_port_info(seq, ev->data.addr.client, ev->data.addr.port, pinfo) >= 0 &&
                        shouldConnect(cinfo, pinfo, seqClient))
                    {
                        connectSource(ev->data.addr.client, ev->data.addr.port, snd_seq_port_info_get_name(pinfo),
                                      snd_seq_client_info_get_name(cinfo));
                    }
                    continue;
                }

                if (ev->source.client == SND_SEQ_CLIENT_SYSTEM)
                    continue;

                snd_midi_event_reset_decode(midiParser);
                const long len = snd_midi_event_decode(midiParser, data, sizeof(data), ev);
                if (len <= 0 || len > static_cast<long>(kMaxMIDIInputMessageSize))
                    continue; // sysex and other long messages are not passed on

                if (padRemap && ev->source.client == padClient && ev->source.port == padPort
                    && ! fixPadMessage(data, len))
                    continue;

                const RecursiveMutexLocker rml(midiInLock);
                midiInBufferPending.writeByte(static_cast<uint8_t>(len));
                midiInBufferPending.writeCustomData(data, static_cast<uint32_t>(len));
                for (long i = len; i < static_cast<long>(kMaxMIDIInputMessageSize); ++i)
                    midiInBufferPending.writeByte(0);
                midiInBufferPending.commitWrite("MpcAlsaBridge::midiLoop");
            }
        }
    }
   #endif

    void closeMidi()
    {
        midiRun = false;

        if (midiThreadRunning)
        {
            pthread_join(midiThread, nullptr);
            midiThreadRunning = false;
        }

        if (midiParser != nullptr)
        {
            snd_midi_event_free(midiParser);
            midiParser = nullptr;
        }

        if (seq != nullptr)
        {
            snd_seq_close(seq);
            seq = nullptr;
        }

       #if DISTRHO_PLUGIN_WANT_MIDI_INPUT || DISTRHO_PLUGIN_WANT_MIDI_OUTPUT
        midiAvailable = false;
       #endif
    }
};

#endif // MPC_ALSA_BRIDGE_HPP_INCLUDED
