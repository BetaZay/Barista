#include "drh/encoder/x264/slice.h"
#include "drh/encoder/x264/bit_writer.h"
#include <fstream>
#include "drh/encoder/x264/minih264e.h"
#include "drh/encoder/x264/native_encoder.h"
#include "drh/encoder/x264/reconstruction.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

static void FillPlanarPredictionFrame(std::vector<unsigned char>& pixels)
{
    // Ramps above and to the left give the 16x16 plane a slope. Sparse
    // edges in the neighboring flat block distinguish a plane from DC.
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 864; ++x)
        {
            const int localX = x % 16, localY = y % 16;
            int value;
            if (y % 32 < 16)
                value = 80 + 6 * localX;
            else if (x % 32 < 16)
                value = 80 + 6 * localY;
            else
                value = localX == 15 && (localY == 0 || localY == 8 || localY == 15) ? 170 : 128;
            pixels[y * 864 + x] = static_cast<unsigned char>(value);
        }
    std::fill(pixels.begin() + 864 * 480, pixels.end(), 128);
}

int main(int argc, char** argv)
{
    if (argc != 4 && argc != 5)
        throw std::runtime_error("expected CAVLC, CABAC and reconstruction output paths");
    using namespace barista::drh::x264;
    EncoderOptions options;
    options.disablePlanarPrediction = argc != 5 || std::string(argv[4]) != "planar";
    options.fastSearch = argc == 5 && std::string(argv[4]) == "fast";
    if (argc == 5 && std::string(argv[4]) == "qp28") options.gamepadQp = 28;
    if (argc == 5 && std::string(argv[4]) == "qp30") options.gamepadQp = 30;
    NativeEncoder native(options);
    std::string error;
    if (!native.IsValid() || native.Encode({}, false, error) || error.empty())
        throw std::runtime_error("native encoder must reject incomplete pictures");
    H264E_create_param_t create{};
    create.width = 864; create.height = 480;
    create.num_layers = 1; create.const_input_flag = 1;
    create.b_drh_mode = 1;
    create.disable_planar_prediction_flag = options.disablePlanarPrediction;
    // Match the native trial's motion policy while retaining full CAVLC;
    // both independently decoded streams must match every reference pixel.
    create.disable_subpixel_motion_flag = 1;
    create.disable_pskip_flag = 1;
    create.zero_motion_flag = 1;
    int persistentSize, scratchSize;
    if (H264E_sizeof(&create, &persistentSize, &scratchSize))
        throw std::runtime_error("invalid encoder parameters");
    auto* enc = static_cast<H264E_persist_t*>(std::aligned_alloc(64, (persistentSize + 63) & ~63));
    auto* scratch = static_cast<H264E_scratch_t*>(std::aligned_alloc(64, (scratchSize + 63) & ~63));
    if (!enc || !scratch || H264E_init(enc, &create))
        throw std::runtime_error("encoder initialization failed");
    std::vector<unsigned char> pixels(864 * 480 * 3 / 2, 128);
    std::ofstream baseline(argv[1], std::ios::binary);
    std::ofstream out(argv[2], std::ios::binary);
    std::ofstream reconstructed(argv[3], std::ios::binary);
    reconstructed.exceptions(std::ios::badbit | std::ios::failbit);
    baseline.exceptions(std::ios::badbit | std::ios::failbit);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    unsigned number = 0;
    std::optional<barista::drh::EncodedVideoFrame> retainedFrame;
    std::vector<uint8_t> retainedBytes;
    for (unsigned index = 0; index < 300; ++index)
    {
    const bool idr = index == 0 || index == 270 || index == 271;
    if (idr) number = 0;
    CabacSlice slice(idr);
    for (int y = 0; y < 480; ++y)
        for (int x = 0; x < 864; ++x)
            pixels[y * 864 + x] = 16 + ((x + y + index * 3 + ((x / 13 ^ y / 11) & 7) * 17) % 220);
    for (unsigned y = 0; y < 240; ++y)
        for (unsigned x = 0; x < 432; ++x)
        {
            pixels[864 * 480 + y * 432 + x] = 32 + ((x * 3 + y + index * 2) % 192);
            pixels[864 * 480 * 5 / 4 + y * 432 + x] = 32 + ((x + y * 5 + index * 3) % 192);
        }
    if (!options.disablePlanarPrediction && index == 0)
        FillPlanarPredictionFrame(pixels);
    H264E_io_yuv_t input{{pixels.data(), pixels.data() + 864 * 480, pixels.data() + 864 * 480 * 5 / 4}, {864,432,432}};
    H264E_run_param_t run{};
    run.encode_speed = options.fastSearch ? 9 : 5;
    run.frame_type = idr ? H264E_FRAME_TYPE_KEY : H264E_FRAME_TYPE_P;
    run.qp_min = run.qp_max = options.gamepadQp;
    run.drh_cabac_context = &slice;
    unsigned char* coded; int size;
    if (H264E_encode(enc, scratch, &run, &input, &coded, &size))
        throw std::runtime_error("encode failed");
    baseline.write(reinterpret_cast<char*>(coded), size);
    const auto reference = Reconstruction(enc);
    // Include coded padding hidden by the implicit SPS crop: these pixels
    // still participate in motion compensation on subsequent pictures.
    for (int plane = 0; plane < 3; ++plane)
    {
        const int width = plane ? 432 : 864;
        const int height = plane ? 240 : 480;
        for (int row = 0; row < height; ++row)
            reconstructed.write(reinterpret_cast<const char*>(reference.yuv[plane] +
                row * reference.stride[plane]), width);
    }
    auto frame = slice.Finish(index);
    // The first frame must become an IDR without an explicit request. Rejected
    // inputs must not advance either the reference picture or frame numbering.
    auto nativeFrame = native.Encode(pixels, idr && index != 0, error);
    if (!nativeFrame || !error.empty() || nativeFrame->idr != idr ||
        nativeFrame->chunks.size() != frame.chunks.size())
        throw std::runtime_error("native adapter failed: " + error);
    for (size_t chunk = 0; chunk < frame.chunks.size(); ++chunk)
    {
        const auto& actual = nativeFrame->chunks[chunk];
        const auto& expected = frame.chunks[chunk];
        if (actual.bytes != expected.bytes || actual.nalType != expected.nalType ||
            actual.referencePriority != expected.referencePriority ||
            actual.firstMacroblock != expected.firstMacroblock ||
            actual.lastMacroblock != expected.lastMacroblock)
            throw std::runtime_error("native adapter changed CABAC output");
    }
    if (index == 0)
    {
        retainedBytes = nativeFrame->chunks[0].bytes;
        retainedFrame = std::move(nativeFrame);
    }
    if (retainedFrame->chunks[0].bytes != retainedBytes)
        throw std::runtime_error("encoding overwrote a previously returned frame");
    const uint32_t header = idr ? 0x25b804ff : 0x21e003ff | ((number & 255) << 13);
    std::vector<uint8_t> data{uint8_t(header >> 24),uint8_t(header >> 16),uint8_t(header >> 8),uint8_t(header)};
    for (auto& chunk : frame.chunks)
        data.insert(data.end(), chunk.bytes.begin(), chunk.bytes.end());
    auto escaped = EscapeH264Rbsp(data);
    const unsigned char headers[]{0,0,0,1,0x67,0x64,0,0x20,0xac,0x2b,0x40,0x6c,0x1e,0xf3,0x68,
        0,0,0,1,0x68,0xee,0x06,0x0c,0xe8,0,0,0,1};
    if (idr) out.write(reinterpret_cast<const char*>(headers), sizeof(headers));
    else out.write("\0\0\0\1", 4);
    out.write(reinterpret_cast<const char*>(escaped.data()), escaped.size());
    ++number;
    }
    std::free(enc); std::free(scratch);
}
