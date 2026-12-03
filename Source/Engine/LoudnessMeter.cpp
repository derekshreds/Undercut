#include "LoudnessMeter.h"
#include "../../Plugins/KWeighting.h"
#include <algorithm>
#include <cmath>

namespace studio
{
namespace
{
static_assert(std::atomic<float>::is_always_lock_free && std::atomic<std::uint64_t>::is_always_lock_free,
              "Loudness publication requires lock-free sample and counter atomics.");
constexpr double pi = 3.14159265358979323846, offset = -.691, absoluteGate = -70.;
double loudness(double energy) noexcept
{
    return energy > 1.e-30 ? offset + 10. * std::log10(energy) : LoudnessMeter::unavailable;
}
}

void LoudnessMeter::RangeDistribution::clear() noexcept
{
    bins.fill({});
    accepted = {};
    first = binCount; last = -1;
}

void LoudnessMeter::RangeDistribution::add(double mean) noexcept
{
    const auto db = loudness(mean);
    if (db < absoluteGate) return;
    const auto index = std::clamp(int(std::floor((db-absoluteGate)*10.)),0,binCount-1);
    bins[size_t(index)].add(mean,1);
    accepted.add(mean,1);
    first=std::min(first,index);last=std::max(last,index);
}

std::array<float,2> LoudnessMeter::RangeDistribution::percentiles() const noexcept
{
    std::array<float,2> result {unavailable,unavailable};
    if (accepted.count == 0) return result;
    const double gateDb=std::max(absoluteGate,loudness(accepted.sum/double(accepted.count))-20.);
    auto start=std::max(first,std::clamp(int(std::floor((gateDb-absoluteGate)*10.)),0,binCount-1));
    // The gate can cross a 0.1-LU bin. Evaluate that boundary with its
    // actual mean energy. Quantile levels also retain original bin energy.
    const auto& boundary=bins[size_t(start)];
    if (boundary.count && loudness(boundary.sum/double(boundary.count))<gateDb) ++start;
    std::uint64_t eligible=0;
    for(int i=start;i<=last;++i) eligible+=bins[size_t(i)].count;
    if (!eligible) return result;
    const auto lowRank=std::uint64_t(std::llround(.10*double(eligible-1)));
    const auto highRank=std::uint64_t(std::llround(.95*double(eligible-1)));
    std::uint64_t seen=0;
    for(int i=start;i<=last;++i)
    {
        const auto& bin=bins[size_t(i)];
        if (!bin.count) continue;
        const auto next=seen+bin.count;
        if (seen<=lowRank && lowRank<next) result[0]=float(loudness(bin.sum/double(bin.count)));
        if (highRank<next) { result[1]=float(loudness(bin.sum/double(bin.count))); break; }
        seen=next;
    }
    return result;
}

double LoudnessMeter::Biquad::sample(double x, int c) noexcept
{
    const double y = b0 * x + z1[c];
    z1[c] = b1 * x + z2[c] - a1 * y;
    z2[c] = b2 * x - a2 * y;
    return y;
}
LoudnessMeter::LoudnessMeter() noexcept { prepare(48000.); }

const char* LoudnessMeter::channelName(Channel ch) noexcept
{
    switch (ch)
    {
        case Channel::left: return "L";
        case Channel::right: return "R";
        case Channel::centre: return "C";
        case Channel::lfe: return "LFE";
        case Channel::leftSurround: return "Ls";
        case Channel::rightSurround: return "Rs";
        case Channel::leftRear: return "Lrs";
        case Channel::rightRear: return "Rrs";
    }
    return "?";
}

double LoudnessMeter::energyWeight(Channel ch) noexcept
{
    // BS.1770-5 Annex 1, and Annex 3 Tables 4/5 for extended channel beds.
    // A sole 5.x surround pair is nominally ±110 degrees. In a 7.1 bed the
    // sides are ±90 degrees; the separate rear pair is beyond ±120 degrees.
    switch (ch)
    {
        case Channel::lfe: return 0.;
        case Channel::leftSurround:
        case Channel::rightSurround: return 1.41;
        case Channel::left:
        case Channel::right:
        case Channel::centre:
        case Channel::leftRear:
        case Channel::rightRear: return 1.;
    }
    return 0.;
}

bool LoudnessMeter::prepareChannels(double sr, const Channel* order, int channels) noexcept
{
    unsigned seen=0;
    if (!order || channels<1 || channels>maxChannels) { prepare(0.); return false; }
    for (int i=0;i<channels;++i)
    {
        const auto role=static_cast<unsigned>(order[i]);
        if(role>=maxChannels || (seen&(1u<<role))!=0) { prepare(0.);return false; }
        seen|=1u<<role;
    }
    if (seen==(1u<<static_cast<unsigned>(Channel::lfe))) { prepare(0.);return false; }
    prepare(sr);
    if (rate==0.) return false;
    channelCount=channels;
    weights.fill(0.);
    for(int i=0;i<channels;++i) weights[size_t(i)]=energyWeight(order[i]);
    return true;
}

void LoudnessMeter::prepare(double sr) noexcept
{
    channelCount=2; weights={1.,1.};
    rate = std::isfinite(sr) && sr >= 4000. && sr <= 768000. ? sr : 0.;
    if (rate > 0)
    {
        metering::designKWeighting(shelf,highpass,rate);
    }
    clearHistory(requested.fetch_add(1) + 1);
}

void LoudnessMeter::requestReset() noexcept { requested.fetch_add(1); }

void LoudnessMeter::clearHistory(std::uint64_t epoch) noexcept
{
    generation = epoch;
    ++histogramGeneration;
    if (histogramGeneration == 0) { history.fill({}); ++histogramGeneration; }
    for (int c = 0; c < maxChannels; ++c) shelf.z1[c] = shelf.z2[c] = highpass.z1[c] = highpass.z2[c] = 0.;
    recent.fill({}); absolute = {};
    rangeHistory.clear(); rangeBounds={unavailable,unavailable};
    frames = hops = hopStart = 0; hopEnergy = 0;
    hopEnd = static_cast<std::uint64_t>(std::max(1LL, std::llround(rate * .01)));
    effectiveGate = integrated = unavailable;
    largestMomentary = largestShortTerm = unavailable;
    publish(unavailable, unavailable);
}

int LoudnessMeter::bin(double db) noexcept
{
    return std::clamp(int(std::floor((db - absoluteGate) * 100.)), 0, bins - 1);
}
LoudnessMeter::Energy LoudnessMeter::above(int index) const noexcept
{
    Energy result;
    for (int j = bins - index; j > 0; j -= j & -j)
        if (history[size_t(j)].generation == histogramGeneration)
        {
            const auto& x = history[size_t(j)].energy;
            result.add(x.sum, x.count);
        }
    return result;
}
LoudnessMeter::Energy LoudnessMeter::gatedEnergy(double threshold) const noexcept
{
    const int boundary = bin(threshold);
    const auto withBoundary = above(boundary);
    const auto gated = above(boundary + 1);
    auto edge = withBoundary; edge.remove(gated);
    return edge.count > 0 && loudness(edge.sum / double(edge.count)) >= threshold ? withBoundary : gated;
}
float LoudnessMeter::integratedAtGain(float linear) const noexcept
{
    if (!absolute.count || !(linear > 0.f && linear <= 1.f)) return unavailable;
    const double shift = 20. * std::log10(double(linear));
    const auto threshold = absoluteGate - shift;
    auto eligible = gatedEnergy(threshold);
    if (!eligible.count) return unavailable;
    eligible = gatedEnergy(std::max(threshold, loudness(eligible.sum / double(eligible.count)) - 10.));
    return eligible.count > 0 ? float(loudness(eligible.sum / double(eligible.count)) + shift) : unavailable;
}
void LoudnessMeter::include(double energy) noexcept
{
    const double db = loudness(energy);
    if (db < absoluteGate) return;
    absolute.add(energy, 1);
    for (int j = bins - bin(db); j <= bins; j += j & -j)
    {
        auto& n = history[size_t(j)];
        if (n.generation != histogramGeneration) { n.energy = {}; n.generation = histogramGeneration; }
        n.energy.add(energy, 1);
    }
    const double threshold = std::max(absoluteGate, loudness(absolute.sum / double(absolute.count)) - 10.);
    effectiveGate = float(threshold);
    const auto gated = gatedEnergy(threshold);
    if (gated.count > 0) integrated = float(loudness(gated.sum / double(gated.count)));
}
void LoudnessMeter::finishHop() noexcept
{
    recent[size_t(hops % recent.size())] = {hopEnergy, frames - hopStart};
    ++hops;
    double momentary = unavailable, shortTerm = unavailable;
    if (hops >= momentarySlices)
    {
        Energy window;
        for (int j = 1; j <= momentarySlices; ++j)
        {
            const auto& x = recent[size_t((hops - j) % recent.size())];
            window.add(x.sum, x.count);
        }
        const auto mean = window.sum / double(window.count);
        momentary = loudness(mean);
        if (hops % slicesPerGateHop == 0) include(mean);
        if (hops >= recent.size())
        {
            Energy threeSeconds;
            for (const auto& x : recent) threeSeconds.add(x.sum, x.count);
            const auto shortPower = threeSeconds.sum / double(threeSeconds.count);
            shortTerm = loudness(shortPower);
            if (hops % slicesPerGateHop == 0)
            {
                rangeHistory.add(shortPower);
                rangeBounds=rangeHistory.percentiles();
            }
        }
    }
    for (int c = 0; c < channelCount; ++c)
        for (double* state : {&shelf.z1[c], &shelf.z2[c], &highpass.z1[c], &highpass.z2[c]})
            if (std::abs(*state) < 1.e-24) *state = 0.;
    hopEnergy = 0.; hopStart = frames;
    hopEnd = static_cast<std::uint64_t>(std::llround((hops + 1) * rate * .01));
    largestMomentary = std::max(largestMomentary, float(momentary));
    largestShortTerm = std::max(largestShortTerm, float(shortTerm));
    publish(float(momentary), float(shortTerm));
}

template<class Accumulate>
void LoudnessMeter::consume(int n,bool valid,Accumulate accumulate) noexcept
{
    const auto requestedEpoch=requested.load();
    if (requestedEpoch!=generation) clearHistory(requestedEpoch);
    if (!valid || n<=0 || rate==0.) return;
    for(int offsetInBlock=0;offsetInBlock<n;)
    {
        const int count=int(std::min<std::uint64_t>(n-offsetInBlock,hopEnd-frames));
        hopEnergy+=accumulate(offsetInBlock,count);
        frames+=count;offsetInBlock+=count;
        if(frames==hopEnd)finishHop();
    }
}

void LoudnessMeter::push(const float* left,const float* right,int n) noexcept
{
    // Keep the live mix and mono readers on their original unweighted path.
    consume(n,left!=nullptr,[&](int offset,int count){
        double sum=0.;
        for(int j=0;j<count;++j)
        {
            const int k=offset+j;
            const double l=highpass.sample(shelf.sample(std::isfinite(left[k])?left[k]:0.f,0),0);
            sum+=l*l;
            if(right)
            {
                const double r=highpass.sample(shelf.sample(std::isfinite(right[k])?right[k]:0.f,1),1);
                sum+=r*r;
            }
        }
        return sum;
    });
}

void LoudnessMeter::pushChannels(const float* const* planes,int channels,int n) noexcept
{
    if (planes && channels==2 && channelCount==2 && weights[0]==1. && weights[1]==1.
        && planes[0] && planes[1])
    {
        push(planes[0],planes[1],n);
        return;
    }
    consume(n,planes && channels==channelCount,[&](int offset,int count){
        double sum=0.;
        for(int c=0;c<channelCount;++c)
        {
            const double weight=weights[size_t(c)];
            if(weight==0.) continue;
            const auto* plane=planes[c];
            double energy=0.;
            for(int j=0;j<count;++j)
            {
                const float sample=plane?plane[offset+j]:0.f;
                const double k=highpass.sample(shelf.sample(std::isfinite(sample)?sample:0.f,c),c);
                energy+=k*k;
            }
            sum+=weight*energy;
        }
        return sum;
    });
}
void LoudnessMeter::publish(float momentary, float shortTerm) noexcept
{
    sequence.fetch_add(1);
    m.store(momentary); s.store(shortTerm); i.store(integrated); gate.store(effectiveGate);
    maxM.store(largestMomentary); maxS.store(largestShortTerm);
    low.store(rangeBounds[0]); high.store(rangeBounds[1]);
    publishedHops.store(hops); published.store(generation);
    sequence.fetch_add(1);
}
LoudnessMeter::Reading LoudnessMeter::read() const noexcept
{
    for (int retry = 0; retry < 4; ++retry)
    {
        const auto start = sequence.load();
        if (start & 1) continue;
        const auto stamp = published.load();
        Reading snapshot {m.load(), s.load(), i.load(), gate.load(), publishedHops.load() * .01, maxM.load(), maxS.load()};
        snapshot.rangeLow=low.load();snapshot.rangeHigh=high.load();
        if (std::isfinite(snapshot.rangeLow) && std::isfinite(snapshot.rangeHigh))
            snapshot.loudnessRange=std::max(0.f,snapshot.rangeHigh-snapshot.rangeLow);
        if (start == sequence.load() && stamp == requested.load()) return snapshot;
    }
    return {};
}
LoudnessMeter::Reading LoudnessMeter::fileReading() const noexcept
{
    auto result=read();
    if (hops<shortTermSlices || rate<=0 || generation!=requested.load()) return result;
    // The EBU file measurement includes a 1.5 s silent tail for LRA only.
    // Clone just the small range histogram and 3 s window, never the much
    // larger integrated-block history. This method leaves live metering intact.
    auto distribution=rangeHistory;
    auto window=recent;
    auto padShelf=shelf, padHighpass=highpass;
    auto frame=frames,ticks=hops,start=hopStart,next=hopEnd;
    double pending=hopEnergy;
    const auto end=frame+std::uint64_t(std::llround(rate*1.5));
    while(frame<end)
    {
        const auto count=std::min(end-frame,next-frame);
        for(std::uint64_t j=0;j<count;++j)
            for(int c=0;c<channelCount;++c)
            {
                if (weights[size_t(c)]==0.) continue;
                const auto residual=padHighpass.sample(padShelf.sample(0.,c),c);
                pending+=weights[size_t(c)]*residual*residual;
            }
        frame+=count;
        if(frame!=next)break;
        window[size_t(ticks%window.size())]={pending,frame-start};
        pending=0;start=frame;++ticks;
        if(ticks%slicesPerGateHop==0)
        {
            Energy threeSeconds;
            for(const auto& e:window)threeSeconds.add(e.sum,e.count);
            distribution.add(threeSeconds.sum/double(threeSeconds.count));
        }
        for(int c=0;c<channelCount;++c)
            for(double* z:{&padShelf.z1[c],&padShelf.z2[c],&padHighpass.z1[c],&padHighpass.z2[c]})
                if(std::abs(*z)<1.e-24)*z=0.;
        next=std::uint64_t(std::llround((ticks+1)*rate*.01));
    }
    const auto bounds=distribution.percentiles();
    result.rangeLow=bounds[0];result.rangeHigh=bounds[1];
    result.loudnessRange=std::isfinite(bounds[0])&&std::isfinite(bounds[1])?std::max(0.f,bounds[1]-bounds[0]):unavailable;
    return result;
}

}
