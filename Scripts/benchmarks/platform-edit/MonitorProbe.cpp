// Process the same little-endian interleaved stereo floats on either delivery platform.
#include "../../../Source/Engine/StereoCompatibility.h"
#include "../../../Source/Engine/StereoMonitor.h"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

int main(int argc, char **argv)
{
    if (argc != 5)
        return 1;
    const int rate = std::stoi(argv[1]);
    if (rate < 8000 || rate > 192000)
        return 1;
    std::ifstream input(argv[2], std::ios::binary | std::ios::ate);
    const auto bytes = input.tellg();
    if (!input || bytes <= 0 || bytes % 8 != 0)
        return 2;
    input.seekg(0);
    std::ofstream audio(argv[3], std::ios::binary), report(argv[4]);
    if (!audio || !report)
        return 3;
    const std::int64_t frames = bytes / 8;
    studio::StereoMonitor bus;
    bus.prepare(rate);
    studio::stereo::Accumulator audit(rate, frames);
    const studio::MonitorMode modes[]{studio::MonitorMode::stereo, studio::MonitorMode::mono,
                                      studio::MonitorMode::side,   studio::MonitorMode::left,
                                      studio::MonitorMode::right,  studio::MonitorMode::swap};
    std::array<float, 257> l{}, r{};
    std::array<float, 514> packed{};
    for (std::int64_t pos = 0; pos < frames;)
    {
        const auto section = pos / (rate / 2);
        const int n = int(std::min({std::int64_t(l.size()), frames - pos, (section + 1) * (rate / 2) - pos}));
        if (!input.read(reinterpret_cast<char *>(packed.data()), 8 * n))
            return 4;
        for (int i = 0; i < n; ++i)
        {
            l[i] = packed[2 * i];
            r[i] = packed[2 * i + 1];
        }
        audit.push(l.data(), r.data(), n);
        bus.setMode(modes[section % 6]);
        bus.setDim((section % 4) == 1);
        bus.process(l.data(), r.data(), n);
        for (int i = 0; i < n; ++i)
        {
            packed[2 * i] = l[i];
            packed[2 * i + 1] = r[i];
        }
        if (!audio.write(reinterpret_cast<const char *>(packed.data()), n * 8))
            return 5;
        pos += n;
    }
    auto measured = audit.finish();
    report << std::setprecision(15) << "frames," << frames << "\npassages," << measured.count << '\n';
    for (int b = 0; b < 2; ++b)
        report << "band," << b << ',' << measured.total[b].foldLossDb() << ','
               << measured.total[b].correlation() << '\n';
    for (const auto &p : measured.passages)
        report << "passage," << p.bass << ',' << p.start << ',' << p.end << ',' << p.energy.foldLossDb()
               << '\n';
    return report && audio ? 0 : 6;
}
