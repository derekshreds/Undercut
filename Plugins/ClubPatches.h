#pragma once

namespace studio::clubPatches
{
struct Control {const char* id;float value;};
inline constexpr Control saw[]{{"oscillatorBandwidth",1},{"oscAShape",0},{"oscALevel",87},{"oscAUnison",4},{"oscAExtra",4},{"oscADetune",17.8f},{"oscAWidth",96},
        {"oscBShape",0},{"oscBTune",0},{"oscBLevel",64},{"oscBUnison",3},{"oscBExtra",1},{"oscBDetune",7.1f},{"oscBWidth",62},
        {"cutoff",760},{"resonance",24},{"envAmount",17},{"ampAttack",5},{"ampDecay",485},{"ampSustain",66},{"ampRelease",103},
        {"filterAttack",9},{"filterDecay",440},{"filterSustain",24},{"filterRelease",370},{"lfoRate",.19f},{"lfoPitch",1.5f},{"lfoFilter",1.9f},
        {"delayTime",362.90323f},{"delayMix",4},{"delayFeedback",17},{"output",-7}};
inline constexpr Control pulse[]{{"oscillatorBandwidth",1},{"oscAShape",0},{"oscAUnison",4},{"oscAExtra",1},{"oscADetune",11},{"oscAWidth",81},
        {"oscBShape",0},{"oscBTune",12},{"oscBLevel",19},{"oscBUnison",2},{"oscBDetune",5},{"cutoff",550},{"resonance",34},
        {"envAmount",32},{"ampAttack",3},{"ampDecay",420},{"ampSustain",20},{"ampRelease",170},{"filterAttack",3},{"filterDecay",198},{"filterSustain",2},
        {"delayTime",362.90323f},{"delayFeedback",34},{"delayMix",23},{"lfoRate",.32f},{"lfoPitch",.6f},{"output",-7.5f}};
inline constexpr Control low[]{{"oscillatorBandwidth",1},{"oscAShape",0},{"oscAUnison",1},{"oscAExtra",0},{"oscAWidth",0},{"oscALevel",100},
        {"oscBShape",3},{"oscBTune",0},{"oscBLevel",65},{"oscBUnison",1},{"oscBWidth",0},{"layerBLevel",22},{"oscCShape",0},{"oscCTune",12},
        {"oscCLevel",65},{"oscCUnison",1},{"oscCWidth",0},{"oscDLevel",0},{"layerBCutoff",430},{"layerBEnvAmount",14},{"layerBAmpAttack",3},{"layerBAmpRelease",48},
        {"cutoff",205},{"resonance",26},{"envAmount",26},{"ampAttack",3},{"ampDecay",198},{"ampSustain",75},{"ampRelease",41},{"filterDecay",158},
        {"filterAttack",2},{"filterSustain",4},{"filterRelease",80},{"lfoPitch",0},{"lfoFilter",0},{"delayMix",0},{"voiceMode",1},{"glideTime",29},{"output",-4}};
inline constexpr Control lead[]{{"oscillatorBandwidth",1},{"oscAShape",0},{"oscALevel",78},{"oscAUnison",4},{"oscAExtra",2},{"oscADetune",19},{"oscAWidth",87},
        {"oscBShape",0},{"oscBTune",-12},{"oscBLevel",31},{"oscBUnison",4},{"oscBDetune",10},{"oscBWidth",70},{"cutoff",1080},{"resonance",25},
        {"envAmount",15},{"ampAttack",31},{"ampDecay",420},{"ampSustain",78},{"ampRelease",355},{"filterAttack",54},{"filterDecay",450},{"filterSustain",35},
        {"lfoRate",4.7f},{"lfoPitch",2.7f},{"lfoFilter",.3f},{"delayTime",362.90323f},{"delayFeedback",36},{"delayMix",22},{"output",-6}};
}
