/*
 * Exercise the built libcamera 0.7.2 CPU software ISP with synthetic SGRBG10.
 * The 1932x1092 input uses the KANO sensor stride and the 1924x1092 NV12
 * output requires the minigbm-compatible 1984-byte pitch.
 *
 * This is a host test. memfd buffers do not exercise DMA-BUF synchronization
 * or the Android camera HAL. No real camera images are used.
 */
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <sys/mman.h>
#include <unistd.h>

#include <jpeglib.h>
#include <libcamera/camera_manager.h>
#include <libcamera/color_space.h>
#include <libcamera/formats.h>
#include <libcamera/framebuffer.h>
#include <libcamera/stream.h>
#include <libyuv/convert_argb.h>
#include <libyuv/convert_from_argb.h>
#include <libyuv/planar_functions.h>

#include "libcamera/internal/software_isp/debayer_params.h"
#include "libcamera/internal/software_isp/swstats_cpu.h"

#include "debayer_cpu.h"

using namespace libcamera;

static constexpr unsigned int kW = 1932, kH = 1092, kStride = 3904;
static constexpr size_t kGuard = 4096;

struct Buf {
  std::unique_ptr<FrameBuffer> fb;
  uint8_t *map = nullptr;
  size_t size = 0;
};

static Buf memfdBuffer(const std::vector<unsigned int> &planeSizes) {
  Buf b;
  for (unsigned int s : planeSizes)
    b.size += s;
  int fd = memfd_create("nv12test", MFD_CLOEXEC);
  if (fd < 0 || ftruncate(fd, b.size + kGuard) < 0) {
    perror("memfd");
    exit(2);
  }
  SharedFD sfd(std::move(fd));
  std::vector<FrameBuffer::Plane> planes;
  unsigned int offset = 0;
  for (unsigned int s : planeSizes) {
    planes.push_back({sfd, offset, s});
    offset += s;
  }
  b.map = static_cast<uint8_t *>(mmap(nullptr, b.size + kGuard,
                                      PROT_READ | PROT_WRITE, MAP_SHARED,
                                      sfd.get(), 0));
  if (b.map == MAP_FAILED) {
    perror("mmap");
    exit(2);
  }
  memset(b.map, 0xa5, b.size + kGuard);
  b.fb = std::make_unique<FrameBuffer>(planes);
  return b;
}

static bool saveJpeg(const uint8_t *y, const uint8_t *uv, int width, int height,
                     int pitch, int scene, bool ccm) {
  std::vector<uint8_t> bgra(size_t(width) * height * 4);
  if (libyuv::NV12ToARGB(y, pitch, uv, pitch, bgra.data(), width * 4, width,
                         height))
    return false;
  char name[80];
  std::snprintf(name, sizeof(name), "host-ccm%d-scene%d.jpg", ccm, scene);
  FILE *f = std::fopen(name, "wb");
  if (!f)
    return false;
  jpeg_compress_struct info{};
  jpeg_error_mgr err{};
  info.err = jpeg_std_error(&err);
  jpeg_create_compress(&info);
  jpeg_stdio_dest(&info, f);
  info.image_width = width;
  info.image_height = height;
  info.input_components = 3;
  info.in_color_space = JCS_RGB;
  jpeg_set_defaults(&info);
  jpeg_set_quality(&info, 90, TRUE);
  jpeg_start_compress(&info, TRUE);
  std::vector<uint8_t> row(width * 3);
  while (info.next_scanline < info.image_height) {
    const uint8_t *src = bgra.data() + size_t(info.next_scanline) * width * 4;
    for (int n = 0; n < width; n++) {
      row[3 * n] = src[4 * n + 2];
      row[3 * n + 1] = src[4 * n + 1];
      row[3 * n + 2] = src[4 * n];
    }
    JSAMPROW line = row.data();
    jpeg_write_scanlines(&info, &line, 1);
  }
  jpeg_finish_compress(&info);
  jpeg_destroy_compress(&info);
  std::fclose(f);
  return true;
}
static bool checkJpeg(int scene, bool ccm) {
  static int colorWithoutCcm = -1;
  char name[80];
  std::snprintf(name, sizeof(name), "host-ccm%d-scene%d.jpg", ccm, scene);
  FILE *file = std::fopen(name, "rb");
  if (!file)
    return false;

  jpeg_decompress_struct info{};
  jpeg_error_mgr error{};
  info.err = jpeg_std_error(&error);
  jpeg_create_decompress(&info);
  jpeg_stdio_src(&info, file);
  jpeg_read_header(&info, TRUE);
  jpeg_start_decompress(&info);
  if (info.output_width != 1924 || info.output_height != 1092 ||
      info.output_components != 3)
    return false;
  std::vector<uint8_t> row(info.output_width * 3);
  uint8_t left = 0, right = 0;
  while (info.output_scanline < info.output_height) {
    JSAMPROW rows[] = {row.data()};
    jpeg_read_scanlines(&info, rows, 1);
    if (info.output_scanline == 401) {
      left = row[500 * 3];
      right = row[1300 * 3];
    }
  }
  jpeg_finish_decompress(&info);
  jpeg_destroy_decompress(&info);
  std::fclose(file);
  if (scene < 3 &&
      ((left > 190) != (scene == 1) || (right > 190) != (scene == 2)))
    return false;
  if (scene == 3) {
    if (!ccm)
      colorWithoutCcm = left;
    else if (colorWithoutCcm < 0 || left == colorWithoutCcm)
      return false;
  }
  std::printf("JPEG_DECODE_PASS ccm=%d scene=%d left=%u right=%u\n", ccm, scene,
              left, right);
  return true;
}

int main() {
  constexpr unsigned w = 1924, h = 1092, stride = 1984;
  CameraManager cm;
  StreamConfiguration inCfg;
  inCfg.pixelFormat = formats::SGRBG10;
  inCfg.size = {kW, kH};
  inCfg.stride = kStride;
  DebayerParams params;
  params.blackLevel = RGB<float>({16 / 1024.0f, 16 / 1024.0f, 16 / 1024.0f});
  params.gamma = 1 / 2.2f;
  params.gains = RGB<float>({1, 1, 1});
  Buf in = memfdBuffer({kStride * kH});
  for (bool ccm : {false, true}) {
    if (ccm)
      params.combinedMatrix = Matrix<float, 3, 3>(
          {1.6f, -0.4f, -0.2f, -0.3f, 1.5f, -0.2f, -0.1f, -0.5f, 1.6f});
    for (int scene = 0; scene < 4; scene++) {
      for (unsigned y = 0; y < kH; y++) {
        uint16_t *line = reinterpret_cast<uint16_t *>(in.map + y * kStride);
        for (unsigned x = 0; x < kW; x++) {
          bool white = scene && x >= unsigned(scene == 1 ? 404 : 1204) &&
                       x < unsigned(scene == 1 ? 624 : 1424) && y >= 300 &&
                       y < 520;
          if (scene == 3) {
            unsigned channel = (y % 2 == 0 && x % 2 == 1)   ? 0
                               : (y % 2 == 1 && x % 2 == 0) ? 2
                                                            : 1;
            const uint16_t colors[] = {700, 300, 100};
            line[x] = colors[channel];
          } else {
            line[x] = white ? 880 : 16;
          }
        }
      }
      struct Run {
        PixelFormat format;
        Buf buffer;
        unsigned stride, frameSize;
      };
      std::vector<Run> runs;
      for (auto fmt : {formats::XRGB8888, formats::NV12}) {
        auto stats = std::make_unique<SwStatsCpu>(cm);
        DebayerCpu deb(std::move(stats), cm);
        unsigned s = 0, n = 0;
        std::tie(s, n) = deb.strideAndFrameSize(fmt, {w, h});
        StreamConfiguration out;
        out.pixelFormat = fmt;
        out.size = {w, h};
        out.stride = s;
        out.frameSize = n;
        out.colorSpace = ColorSpace::Sycc;
        std::vector<std::reference_wrapper<const StreamConfiguration>> outs{
            std::cref(out)};
        if (deb.configure(inCfg, outs, ccm)) {
          std::cerr << "configure failed\n";
          return 1;
        }
        Buf b = fmt == formats::NV12 ? memfdBuffer({s * h, n - s * h})
                                     : memfdBuffer({n});
        deb.start();
        deb.process(scene, in.fb.get(), b.fb.get(), params);
        deb.stop();
        if (b.fb->metadata().status != FrameMetadata::FrameSuccess) {
          std::cerr << "process failed\n";
          return 2;
        }
        for (size_t k = 0; k < kGuard; k++)
          if (b.map[b.size + k] != 0xa5) {
            std::cerr << "guard failed\n";
            return 3;
          }
        runs.push_back({fmt, std::move(b), s, n});
      }
      auto &rgb = runs[0], &nv = runs[1];
      if (nv.stride != stride)
        return 4;
      std::vector<uint8_t> ry(stride * h, 0xa5), ru(w / 2 * h / 2),
          rv(ru.size()), ruv(stride * h / 2, 0xa5);
      if (libyuv::ARGBToJ420(rgb.buffer.map, rgb.stride, ry.data(), stride,
                             ru.data(), w / 2, rv.data(), w / 2, w, h))
        return 5;
      libyuv::MergeUVPlane(ru.data(), w / 2, rv.data(), w / 2, ruv.data(),
                           stride, w / 2, h / 2);
      for (unsigned row = 0; row < h; row++)
        if (memcmp(ry.data() + row * stride, nv.buffer.map + row * stride, w))
          return 6;
      for (unsigned row = 0; row < h / 2; row++)
        if (memcmp(ruv.data() + row * stride,
                   nv.buffer.map + stride * h + row * stride, w))
          return 7;
      int a = nv.buffer.map[400 * stride + 500],
          b = nv.buffer.map[400 * stride + 1300],
          bg = nv.buffer.map[100 * stride + 100];
      std::cout << "ccm=" << ccm << " scene=" << scene << " old=" << a
                << " new=" << b << " background=" << bg
                << " YUV_MATCH GUARD_OK\n";
      if (!saveJpeg(nv.buffer.map, nv.buffer.map + stride * h, w, h, stride,
                    scene, ccm) ||
          !checkJpeg(scene, ccm))
        return 17;
      if (scene == 0 && (a > 20 || b > 20))
        return 8;
      if (scene == 1 && !(a > 100 && b < 20))
        return 9;
      if (scene == 2 && !(b > 100 && a < 20))
        return 10;
    }
  }

  {
    auto stats = std::make_unique<SwStatsCpu>(cm);
    DebayerCpu deb(std::move(stats), cm);
    StreamConfiguration out;
    out.pixelFormat = formats::NV12;
    out.size = {w, h};
    out.stride = stride;
    out.frameSize = stride * h * 3 / 2;
    out.colorSpace = ColorSpace::Sycc;
    std::vector<std::reference_wrapper<const StreamConfiguration>> outs{
        std::cref(out)};
    if (deb.configure(inCfg, outs, false))
      return 11;
    Buf tooShort = memfdBuffer({kStride * kH - 2});
    Buf validOut = memfdBuffer({stride * h, stride * h / 2});
    deb.start();
    deb.process(4, tooShort.fb.get(), validOut.fb.get(), params);
    deb.stop();
    if (validOut.fb->metadata().status != FrameMetadata::FrameError)
      return 12;
    for (auto &plane : validOut.fb->metadata().planes())
      if (plane.bytesused != 0)
        return 13;
    std::cout << "SHORT_INPUT_REJECTED\n";
  }
  {
    auto stats = std::make_unique<SwStatsCpu>(cm);
    DebayerCpu deb(std::move(stats), cm);
    StreamConfiguration out;
    out.pixelFormat = formats::NV12;
    out.size = {w, h};
    out.stride = stride;
    out.frameSize = stride * h * 3 / 2;
    out.colorSpace = ColorSpace::Sycc;
    std::vector<std::reference_wrapper<const StreamConfiguration>> outs{
        std::cref(out)};
    if (deb.configure(inCfg, outs, false))
      return 14;
    Buf wrong = memfdBuffer({stride * h * 3 / 2});
    deb.start();
    deb.process(5, in.fb.get(), wrong.fb.get(), params);
    deb.stop();
    if (wrong.fb->metadata().status != FrameMetadata::FrameError)
      return 15;
    for (auto &plane : wrong.fb->metadata().planes())
      if (plane.bytesused != 0)
        return 16;
    std::cout << "ONE_PLANE_REJECTED\n";
  }
  std::cout << "FULL_DEBAYER_NV12_MOVEMENT_PASS\n";
}
