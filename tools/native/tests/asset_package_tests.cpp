// Testy natywnego odczytu paczek RTX IO (.pkg) przez AssetDataManager runtime:
// wyszukiwanie zasobu po sciezce bezwzglednej (wielkosc liter zachowana),
// dekompresja GDeflate 1.0 na CPU i porownanie bajtow z plikami wzorcowymi
// rozpakowanymi oryginalnym ekstraktorem RTX IO.
//
// Uzycie: asset_package_tests <katalog_z_mod.pkg> <katalog_wzorcowy> [<uszkodzona_paczka_katalog>]
#include "rtx_render/rtx_asset_data_manager.h"
#include "dxvk_format.h"
#include "dxvk_util.h"

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace dxvk;
namespace fs = std::filesystem;

static std::vector<uint8_t> readAll(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static size_t ddsHeaderSize(const std::vector<uint8_t>& b) {
  if (b.size() < 128 || std::memcmp(b.data(), "DDS ", 4) != 0) return 0;
  return 128 + (std::memcmp(b.data() + 84, "DX10", 4) == 0 ? 20 : 0);
}

static int checkTree(const fs::path& pkgDir, const fs::path& refDir) {
  int failures = 0, checked = 0;
  for (const auto& e : fs::recursive_directory_iterator(refDir)) {
    if (!e.is_regular_file()) continue;
    const auto rel = fs::relative(e.path(), refDir);
    const std::string assetPath = (pkgDir / rel).string();
    const auto ref = readAll(e.path());
    const size_t hdr = ddsHeaderSize(ref);
    std::vector<uint8_t> got;
    try {
      Rc<AssetData> a = AssetDataManager::get().findAsset(assetPath);
      if (a == nullptr) {
        std::printf("FAIL %s: nie znaleziono w paczce\n", rel.c_str());
        ++failures; continue;
      }
      const AssetInfo& info = a->info();
      if (info.compression != AssetCompression::GDeflate) {
        std::printf("FAIL %s: oczekiwano kompresji GDeflate\n", rel.c_str());
        ++failures;
      }
      if (info.type == AssetType::Buffer) {
        const auto* p = static_cast<const uint8_t*>(a->data(0, 0));
        got.assign(p, p + info.extent.width);
      } else {
        for (uint32_t l = 0; l < info.mipLevels; ++l) {
          VkExtent3D ext { std::max(1u, info.extent.width >> l), std::max(1u, info.extent.height >> l),
                           std::max(1u, info.extent.depth >> l) };
          const size_t n = util::computeImageDataSize(info.format, ext);
          const auto* p = static_cast<const uint8_t*>(a->data(0, l));
          if (p == nullptr) { got.clear(); break; }
          got.insert(got.end(), p, p + n);
        }
      }
    } catch (const DxvkError& err) {
      std::printf("FAIL %s: wyjatek %s\n", rel.c_str(), err.message().c_str());
      ++failures; continue;
    }
    const std::vector<uint8_t> expected(ref.begin() + hdr, ref.end());
    if (got != expected) {
      std::printf("FAIL %s: dane rozne (%zu vs %zu B)\n", rel.c_str(), got.size(), expected.size());
      ++failures;
    } else {
      std::printf("OK   %s (%zu B)\n", rel.c_str(), got.size());
    }
    ++checked;
  }
  std::printf("sprawdzone: %d, bledy: %d\n", checked, failures);
  return checked > 0 ? failures : 1;
}

// Uszkodzona paczka: kazdy zasob musi zostac odrzucony (wyjatek: blad
// dekompresji albo sumy CRC-32) albo zwrocic dane identyczne ze wzorcem (gdy
// zmienione bajty trafily w niewykorzystane wypelnienie strony GDEFLATE). Nie
// wolno ani przerwac procesu, ani cicho zwrocic blednych danych.
static int checkCorrupted(const fs::path& badDir, const fs::path& refDir) {
  int rejected = 0, intact = 0, silentBad = 0;
  for (const auto& e : fs::recursive_directory_iterator(refDir)) {
    if (!e.is_regular_file()) continue;
    const auto rel = fs::relative(e.path(), refDir);
    const auto ref = readAll(e.path());
    const std::vector<uint8_t> expected(ref.begin() + ddsHeaderSize(ref), ref.end());
    try {
      Rc<AssetData> a = AssetDataManager::get().findAsset((badDir / rel).string());
      if (a == nullptr) { ++rejected; continue; }
      const AssetInfo& info = a->info();
      std::vector<uint8_t> got;
      if (info.type == AssetType::Buffer) {
        const auto* p = static_cast<const uint8_t*>(a->data(0, 0));
        if (p) got.assign(p, p + info.extent.width);
      } else {
        for (uint32_t l = 0; l < info.mipLevels; ++l) {
          VkExtent3D ext { std::max(1u, info.extent.width >> l), std::max(1u, info.extent.height >> l),
                           std::max(1u, info.extent.depth >> l) };
          const auto* p = static_cast<const uint8_t*>(a->data(0, l));
          if (!p) { got.clear(); break; }
          got.insert(got.end(), p, p + util::computeImageDataSize(info.format, ext));
        }
      }
      if (got.empty()) { ++rejected; continue; }
      if (got == expected) { ++intact; continue; }
      std::printf("CICHO BLEDNE DANE %s\n", rel.c_str());
      ++silentBad;
    } catch (const DxvkError&) {
      ++rejected;
    }
  }
  std::printf("uszkodzona paczka: odrzucone %d, nienaruszone %d, ciche bledy %d\n", rejected, intact, silentBad);
  return (silentBad == 0 && rejected > 0) ? 0 : 1;
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "uzycie: %s <pkg_dir> <ref_dir> [<bad_pkg_dir>]\n", argv[0]);
    return 2;
  }
  std::vector<fs::path> paths { fs::path(argv[1]) };
  if (argc > 3) paths.push_back(fs::path(argv[3]));
  AssetDataManager::get().setSearchPaths(paths);
  int rc = checkTree(argv[1], argv[2]) ? 1 : 0;
  if (argc > 3 && checkCorrupted(argv[3], argv[2]) != 0) {
    std::printf("FAIL uszkodzona paczka nie zostala odrzucona\n");
    rc = 1;
  }
  std::printf(rc == 0 ? "WYNIK OK\n" : "WYNIK FAIL\n");
  return rc;
}
