#include "../src/helper/audio/playback_edges.hpp"
#include <cassert>
#include <cmath>

using namespace Soundux::Objects;

int main()
{
    float input[512], output[512]{};
    for (int i = 0; i < 256; ++i)
    {
        input[2 * i] = 1.f;
        input[2 * i + 1] = -0.5f;
    }

    PlaybackEdge voice;
    ReleaseTail tail;
    voice.mix(output, input, 32, 1.f);
    voice.mix(output + 64, input + 64, 224, 1.f);
    assert(output[0] == 0.f && output[190] == 1.f);
    for (int i = 1; i < 256; ++i)
    {
        assert(std::abs(output[2 * i] - output[2 * i - 2]) < 0.011f);
        assert(output[2 * i + 1] == -0.5f * output[2 * i]);
    }

    // Stop one clip while another continues at half volume.
    const auto sustained = voice;
    auto other = voice;
    voice.release(tail);
    float block[512]{};
    tail.drain(block, 17);
    tail.drain(block + 34, 239);
    other.mix(block, input, 256, 0.5f);
    assert(tail.pending == 0);
    assert(block[0] > 1.48f && block[190] == 0.5f && block[511] == -0.25f);
    for (int i = 1; i < 256; ++i)
        assert(std::abs(block[2 * i] - block[2 * i - 2]) < 0.011f);

    // Natural endings at different offsets must match a manual cut.
    for (int space = 0; space <= 256; ++space)
    {
        float end[512]{};
        auto clip = sustained;
        clip.release(tail, end, space);
        tail.drain(end + 2 * space, 256 - space);
        assert(tail.pending == 0);
        for (int i = 0; i < 512; ++i)
            assert(std::abs(end[i] + input[i] * 0.5f - block[i]) < 0.00001f);
    }
}
