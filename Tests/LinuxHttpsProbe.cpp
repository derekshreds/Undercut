#include <juce_core/juce_core.h>
#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 4)
        return 2;

    const auto authority = juce::String(argv[1]);
    const auto port = juce::String(argv[2]);
    const auto outcome = juce::String(argv[3]);
    if ((authority != "127.0.0.1" && authority != "localhost") ||
        port.isEmpty() || !port.containsOnly("0123456789") ||
        port.getIntValue() < 1 || port.getIntValue() > 65535 ||
        (outcome != "accept" && outcome != "reject"))
        return 2;

    const auto url = juce::URL("https://" + authority + ":" + port + "/fixture")
                         .withPOSTData(R"({"part":"local fixture","bpm":128})");
    juce::WebInputStream stream(url, true);
    stream.withConnectionTimeout(4000).withExtraHeaders("Content-Type: application/json");
    const bool connected = stream.connect(nullptr);
    if (outcome == "reject")
    {
        // JUCE's curl implementation can return true after a completed TLS failure.
        if ((!connected || stream.isError()) && stream.getStatusCode() <= 0)
            return 0;
        std::cerr << "Rejected authority returned status " << stream.getStatusCode()
                  << ", connect=" << connected << ", error=" << stream.isError() << '\n';
        return 1;
    }

    if (!connected || stream.isError() || stream.getStatusCode() != 200)
    {
        std::cerr << "HTTPS connection failed with status " << stream.getStatusCode() << '\n';
        return 1;
    }
    if (stream.readEntireStreamAsString() != R"({"result":"local fixture"})")
    {
        std::cerr << "Unexpected HTTPS response\n";
        return 1;
    }
    return 0;
}
