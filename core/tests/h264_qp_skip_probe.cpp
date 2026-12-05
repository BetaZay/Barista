#include "drh/encoder/x264/bit_writer.h"
#include "drh/encoder/x264/slice.h"

#include <iostream>

// A neutral IDR, then a P picture with two flat bright macroblocks in chunk 3.
// The first two chunks have no residual and cannot signal a change of QP.
int main(int argc, char** argv)
{
    using namespace barista::drh::x264;
    if (argc != 2)
        return 1;
    const int qp = std::stoi(argv[1]);
    if (qp != 28 && qp != 30 && qp != 32)
        return 1;
    const uint8_t fixedHeaders[]{0,0,0,1,0x67,0x64,0,0x20,0xac,0x2b,0x40,0x6c,0x1e,0xf3,0x68,
        0,0,0,1,0x68,0xee,0x06,0x0c,0xe8};
    std::cout.write(reinterpret_cast<const char*>(fixedHeaders), sizeof(fixedHeaders));
    for (unsigned picture = 0; picture < 2; ++picture)
    {
        const bool idr = picture == 0;
        CabacSlice slice(idr);
        int previousQp = 32;
        for (unsigned i = 0; i < 1620; ++i)
        {
            CabacMacroblock mb;
            if (idr)
                mb.type = 6; // I16x16 DC prediction
            else if (i == 675 || i == 676)
            {
                mb.type = 0; // P16x16 with zero motion
                mb.cbp = 15;
                for (auto& block : mb.luma)
                    block[0] = 8;
            }
            else if (i % 2)
                mb.type = 0; // Explicit uncoded inter. Even indices default to P-skip.
            slice.Encode(mb, idr ? 0 : qp - previousQp);
            if (mb.cbp)
                previousQp = qp;
        }
        auto frame = slice.Finish(picture);
        const uint32_t header = idr ? 0x25b804ff : 0x21e023ff;
        std::vector<uint8_t> rbsp{uint8_t(header >> 24),uint8_t(header >> 16),uint8_t(header >> 8),uint8_t(header)};
        for (const auto& chunk : frame.chunks)
            rbsp.insert(rbsp.end(), chunk.bytes.begin(), chunk.bytes.end());
        const auto bytes = EscapeH264Rbsp(rbsp);
        std::cout.write("\0\0\0\1", 4);
        std::cout.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }
    return std::cout ? 0 : 1;
}
