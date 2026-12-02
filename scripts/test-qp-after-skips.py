"""Verify the QP change on the first coded inter MB after two empty DRH chunks."""
import subprocess
import sys


def expected(qp):
    width, height = 864, 480
    neutral = bytes([128]) * (width * height * 3 // 2)
    predicted = bytearray(neutral)
    # DC coefficient level 8, H.264 inverse scaling then IDCT: +32/+40/+52.
    luma = {28: 160, 30: 168, 32: 180}[qp]
    for y in range(12 * 16, 13 * 16):
        start = y * width + 27 * 16
        predicted[start:start + 32] = bytes([luma]) * 32
    return neutral + predicted


if __name__ == "__main__":
    probe, ffmpeg = sys.argv[1:]
    for qp in (32, 30, 28):
        stream = subprocess.check_output([probe, str(qp)])
        decoded = subprocess.run([ffmpeg, "-v", "error", "-xerror", "-apply_cropping", "0",
                                  "-f", "h264", "-i", "pipe:0", "-pix_fmt", "yuv420p",
                                  "-f", "rawvideo", "pipe:1"], input=stream, capture_output=True, check=True)
        if decoded.stdout != expected(qp):
            raise RuntimeError(f"wrong decoded pixels after skipped macroblocks at QP{qp}")
