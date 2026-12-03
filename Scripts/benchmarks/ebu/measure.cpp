#include "Source/Engine/LoudnessMeter.h"
#include "Source/Engine/RenderLayout.h"
#include "Plugins/Beacon.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
using namespace juce;
using namespace studio;
int main(int argc, char **argv)
{
    ScopedJuceInitialiser_GUI gui;
    std::cout << std::setprecision(10);
    for (int arg = 1; arg + 2 < argc; arg += 3)
    {
        const int test = std::stoi(argv[arg]);
        File f(String::fromUTF8(argv[arg + 1]));
        WavAudioFormat format;
        auto input = f.createInputStream();
        std::unique_ptr<AudioFormatReader> file(input ? format.createReaderFor(input.release(), true) : nullptr);
        if (!file || file->numChannels < 1 || file->numChannels > LoudnessMeter::maxChannels)
            throw std::runtime_error("Unreadable or unsupported number of channels: "+f.getFileName().toStdString());
        const int channels=int(file->numChannels);
        const String assumption=String::fromUTF8(argv[arg+2]);
        std::array<LoudnessMeter::Channel,LoudnessMeter::maxChannels> order {};
        StringArray speakerNames;
        String provenance="file layout";
        if (assumption=="auto")
        {
            analysisDetail::FileLayout declared;
            const auto status=analysisDetail::describeLayout(f,*file,declared);
            if(status.failed())throw std::runtime_error(status.getErrorMessage().toStdString());
            order=declared.order;
        }
        else
        {
            // Explicit external metadata only. The v05 readme identifies the
            // unlabeled five-channel PCM fixture's plane order.
            const auto roles=StringArray::fromTokens(assumption,",","");
            if(roles.size()!=channels)throw std::runtime_error("Explicit layout has the wrong channel count");
            for(int i=0;i<channels;++i)
            {
                bool found=false;
                for(int role=0;role<LoudnessMeter::maxChannels;++role){
                    auto ch=static_cast<LoudnessMeter::Channel>(role);
                    if(roles[i]==LoudnessMeter::channelName(ch)){order[size_t(i)]=ch;found=true;break;}
                }
                if(!found)throw std::runtime_error("Unknown explicit speaker role");
            }
            provenance="external order (EBU v05 readme)";
        }
        for(int i=0;i<channels;++i)speakerNames.add(LoudnessMeter::channelName(order[size_t(i)]));
        const auto frames = file->lengthInSamples;
        double rate = file->sampleRate;
        constexpr int quantum = 240;
        AudioBuffer<float> samples(channels, quantum);
        MidiBuffer midi;
        auto meter = std::make_unique<LoudnessMeter>();
        if(!meter->prepareChannels(rate,order.data(),channels))throw std::runtime_error("Unsupported program channel mapping");
        auto beacon = devices::makeBeacon();
        beacon->setRateAndBufferSizeDetails(rate, quantum);
        beacon->prepareToPlay(rate, quantum);
        const float neg = -std::numeric_limits<float>::infinity();
        float maxM = neg, maxS = neg, minS = -neg, minM = -neg, maxTp = neg;
        float minAllM = -neg, minAllS = -neg, minI = -neg, maxI = neg, maxMFrom1 = neg, maxSFrom3 = neg;
        std::array<float, 20> segments;
        segments.fill(neg);
        const bool peakTest = test >= 15 && test <= 23;
        const int64 end = frames + (peakTest ? beacon->getLatencySamples() + 256 : 0);
        for (int64 t = 0; t < end; t += quantum)
        {
            int n = int(std::min<int64>(quantum, end - t));
            AudioBuffer<float> out(samples.getArrayOfWritePointers(), channels, n);
            out.clear();
            const int amount = int(std::max<int64>(0, std::min<int64>(n, frames - t)));
            if (amount && !file->read(&out, 0, amount, t, true, true))
            {
                std::cerr << "Read failed\n";
                return 4;
            }
            if (peakTest)
            {
                beacon->processBlockBypassed(out, midi);
                devices::BeaconMeters m;
                devices::readBeaconMeters(*beacon, m);
                maxTp = std::max({maxTp, m.truePeakDb[0], m.truePeakDb[1]});
            }
            else
            {
                meter->pushChannels(out.getArrayOfReadPointers(),channels,n);
                auto r = meter->read();
                if (std::isfinite(r.momentary))
                    minAllM = std::min(minAllM, r.momentary);
                if (std::isfinite(r.shortTerm))
                    minAllS = std::min(minAllS, r.shortTerm);
                if (std::isfinite(r.integrated))
                {
                    minI = std::min(minI, r.integrated);
                    maxI = std::max(maxI, r.integrated);
                }
                if (r.seconds >= 1.)
                    maxMFrom1 = std::max(maxMFrom1, r.momentary);
                if (r.seconds >= 3.)
                    maxSFrom3 = std::max(maxSFrom3, r.shortTerm);
                maxM = std::max(maxM, r.momentary);
                maxS = std::max(maxS, r.shortTerm);
                if (r.seconds >= 1.)
                    minM = std::min(minM, r.momentary);
                if (r.seconds >= 3.)
                    minS = std::min(minS, r.shortTerm);
                // Test 11 has twenty 6 s periods; test 14 has twenty 0.8 s periods.
                if (test == 11 || test == 14)
                {
                    int i = std::clamp(int((t + n - 1) / std::llround(rate * (test == 11 ? 6. : .8))), 0, 19);
                    segments[size_t(i)] = std::max(segments[size_t(i)], test == 11 ? r.shortTerm : r.momentary);
                }
            }
        }
        auto final = meter->read();
        const auto fileResult = peakTest ? final : meter->fileReading();
        if (fileResult.seconds != final.seconds || fileResult.integrated != final.integrated)
            throw std::runtime_error("File LRA altered the actual duration/integrated loudness");
        if (!peakTest && (final.maximumMomentary != maxM || final.maximumShortTerm != maxS))
            throw std::runtime_error("Held loudness maximum does not match observed windows");
        std::cout << test << "\t" << f.getFileName() << "\t" << speakerNames.joinIntoString(",") << "\t" << provenance << "\t" << frames << "\t" << rate << "\t" << maxTp << "\t"
                  << maxM << "\t" << maxS << "\t" << minM << "\t" << minS << "\t" << final.momentary << "\t"
                  << final.shortTerm << "\t" << final.integrated << "\t" << minAllM << "\t" << minAllS << "\t"
                  << minI << "\t" << maxI << "\t" << maxMFrom1 << "\t" << maxSFrom3;
        std::cout << "\t" << final.loudnessRange << "\t" << fileResult.loudnessRange << "\t" << fileResult.rangeLow << "\t" << fileResult.rangeHigh;
        if (test == 11 || test == 14)
            for (auto v : segments)
                std::cout << "\t" << v;
        std::cout << "\n";
    }
}
