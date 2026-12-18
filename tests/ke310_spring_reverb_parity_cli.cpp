// Offline C++20 SpringReverb white-box 6-stage parity CLI for Python <-> C++20 verification.
#include "dsp/SpringReverb.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

int main(int argc, char* argv[])
{
    double sr = 48000.0;
    double amount = 1.0;
    int blockSize = 128;
    std::string inPath;
    std::string outPath;

    for (int i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--sr" && i + 1 < argc) { sr = std::stod(argv[++i]); }
        else if (arg == "--amount" && i + 1 < argc) { amount = std::stod(argv[++i]); }
        else if (arg == "--block" && i + 1 < argc) { blockSize = std::stoi(argv[++i]); }
        else if (arg == "--in" && i + 1 < argc) { inPath = argv[++i]; }
        else if (arg == "--out" && i + 1 < argc) { outPath = argv[++i]; }
        else
        {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    if (inPath.empty() || outPath.empty())
    {
        std::cerr << "Usage: ke310_spring_reverb_parity_cli --sr <fs> --amount <amt> --block <n> --in <in.f64> --out <out.f64>\n";
        return 2;
    }

    std::ifstream ifs(inPath, std::ios::binary | std::ios::ate);
    if (!ifs)
    {
        std::cerr << "Failed to open input file: " << inPath << "\n";
        return 1;
    }
    const std::streamsize byteSize = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    const std::size_t nTotal = static_cast<std::size_t>(byteSize) / sizeof(double);
    std::vector<double> input(nTotal);
    if (nTotal > 0)
    {
        ifs.read(reinterpret_cast<char*>(input.data()), static_cast<std::streamsize>(nTotal * sizeof(double)));
    }
    ifs.close();

    ke310::dsp::SpringReverb revDbg;
    revDbg.prepare(sr);
    ke310::dsp::SpringReverb revInPlace;
    revInPlace.prepare(sr);

    std::vector<double> dryLoaded(nTotal);
    std::vector<double> ioFiltered(nTotal);
    std::vector<double> spring1Out(nTotal);
    std::vector<double> spring2Out(nTotal);
    std::vector<double> wetOut(nTotal);
    std::vector<double> mixOut(nTotal);
    std::vector<double> inPlaceOut = input;

    const int blk = std::max(1, blockSize);
    int pos = 0;
    const int nInt = static_cast<int>(nTotal);
    while (pos < nInt)
    {
        const int nBlk = std::min(blk, nInt - pos);
        const std::size_t off = static_cast<std::size_t>(pos);
        const ke310::dsp::SpringReverbDebugBuffers dbg{
            dryLoaded.data() + off,
            ioFiltered.data() + off,
            spring1Out.data() + off,
            spring2Out.data() + off,
            wetOut.data() + off,
            mixOut.data() + off,
        };
        revDbg.processBlockDebug(input.data() + off, nBlk, amount, dbg);
        revInPlace.processBlock(inPlaceOut.data() + off, nBlk, amount);
        pos += nBlk;
    }

    double maxInPlaceDiff = 0.0;
    for (std::size_t i = 0; i < nTotal; ++i)
    {
        maxInPlaceDiff = std::max(maxInPlaceDiff, std::abs(inPlaceOut[i] - mixOut[i]));
    }
    if (maxInPlaceDiff != 0.0)
    {
        std::cerr << "FAIL: processBlock in-place differs from processBlockDebug mixOut by "
                  << maxInPlaceDiff << "\n";
        return 3;
    }

    std::ofstream ofs(outPath, std::ios::binary);
    if (!ofs)
    {
        std::cerr << "Failed to open output file: " << outPath << "\n";
        return 1;
    }
    const auto writeVec = [&ofs, nTotal](const std::vector<double>& v) {
        if (nTotal > 0)
        {
            ofs.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(nTotal * sizeof(double)));
        }
    };
    writeVec(dryLoaded);
    writeVec(ioFiltered);
    writeVec(spring1Out);
    writeVec(spring2Out);
    writeVec(wetOut);
    writeVec(mixOut);
    ofs.close();
    return 0;
}
