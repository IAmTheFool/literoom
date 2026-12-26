// app/services/lens_profiles.hpp: the lens database and "which profile fits this file"
#pragma once

#include <cstdlib>    // std::getenv
#include <cstring>    // std::memcmp
#include <filesystem> // std::filesystem
#include <string>     // std::string
#include <vector>     // std::vector

#include "engine/io/exif.hpp"       // exif::readPhotoInfo
#include "engine/io/image_meta.hpp" // readFilePrefix, isJpegPath
#include "engine/io/webp_riff.hpp"  // webp_riff::readChunk
#include "engine/lens/lens_db.hpp"  // lensdb
#ifdef LITEROOM_RAW
#include "engine/io/image_formats.hpp" // image_formats::isRawExt
#include "engine/raw/raw_decode.hpp"   // raw::capture
#endif

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> // GetModuleFileNameW
#endif

// The folder the program is in; empty when the system will not say.
inline std::filesystem::path programDir() {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH];
  const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
  if (n > 0 && n < MAX_PATH)
    return std::filesystem::path(std::wstring(buf, n)).parent_path();
  return {};
#else
  std::error_code ec;
  const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::filesystem::path() : exe.parent_path();
#endif
}

// The database folder: $LITEROOM_LENS_DB, a "lensdb" folder beside the program,
// else the one CMake fetched (LITEROOM_LENS_DB_DIR).
inline std::string lensDatabaseDir() {
  std::vector<std::filesystem::path> tries;
  if (const char *env = std::getenv("LITEROOM_LENS_DB"))
    tries.emplace_back(env);
  tries.emplace_back(programDir() / "lensdb");
#ifdef LITEROOM_LENS_DB_DIR
  tries.emplace_back(LITEROOM_LENS_DB_DIR);
#endif
  std::error_code ec;
  for (const std::filesystem::path &d : tries)
    if (std::filesystem::is_directory(d, ec))
      return d.string();
  return {};
}

// Loaded on first use (a few MB of XML), then kept.
inline const lensdb::Database &lensDatabase() {
  static const lensdb::Database db = lensdb::load(lensDatabaseDir());
  return db;
}

// The camera data of a JPEG, TIFF, WebP or RAW file. False: another format, or unreadable.
inline bool readCaptureInfo(const std::string &path, exif::PhotoInfo &info) {
#ifdef LITEROOM_RAW
  if (image_formats::isRawExt(fileExtLower(path))) { // LibRaw: many are TIFF inside, not all
    raw::Capture c;
    if (!raw::capture(path, c))
      return false;
    info = exif::PhotoInfo{};
    info.make = c.make;
    info.model = c.model;
    info.lens = c.lens;
    info.focalLength = c.focalLength;
    info.fNumber = c.fNumber;
    return true;
  }
#endif
  std::vector<uint8_t> bytes;
  if (isJpegPath(path))
    return readFilePrefix(path, 256u << 10, &bytes) &&
           exif::readPhotoInfo(bytes.data(), bytes.size(), &info);
  switch (image_formats::sniffFile(path)) {
  case image_formats::Container::Tiff: // its directories may be anywhere, so the whole file
    return readFilePrefix(path, size_t{1} << 30, &bytes) &&
           exif::readPhotoInfoTiff(bytes, &info);
  case image_formats::Container::WebP:
    if (!webp_riff::readChunk(path, "EXIF", &bytes))
      return false;
    if (bytes.size() >= 6 && std::memcmp(bytes.data(), "Exif\0\0", 6) == 0)
      bytes.erase(bytes.begin(), bytes.begin() + 6);
    return exif::readPhotoInfoTiff(bytes, &info);
  default:
    return false;
  }
}

// The manual list: what Apply Lens Profile could not decide by itself.
struct LensChoices {
  std::vector<const lensdb::Lens *> lenses; // into lensDatabase(), which lives on
  float crop = 0.0f;                        // the camera's; 0 = use each lens's own
  float focal = 0.0f, aperture = 0.0f;      // from the picture; 0 = not recorded
  int page = 0;
};

// The correction for a lens picked from the list.
inline bool lensProfileFromChoice(const LensChoices &c, const lensdb::Lens &lens,
                                  LensProfile &out, std::string &error) {
  float focal = c.focal;
  if (!(focal > 0.0f)) {
    if (lens.maxFocal > lens.minFocal) {
      error = "The picture records no focal length, which a zoom needs";
      return false;
    }
    focal = lens.minFocal;
  }
  if (!lensdb::makeProfile(lens, c.crop > 0.0f ? c.crop : lens.crop, focal, c.aperture, out)) {
    error = "No calibration data for this lens at this focal length";
    return false;
  }
  return true;
}

// Fills the manual list for a picture.
inline bool lensChoicesFor(const std::string &path, LensChoices &out, std::string &error) {
  const lensdb::Database &db = lensDatabase();
  if (db.empty()) {
    error = "No lens database (build with LITEROOM_LENS_DB=ON)";
    return false;
  }
  exif::PhotoInfo info;
  if (!readCaptureInfo(path, info))
    info = exif::PhotoInfo{}; // no camera data: offer everything
  const lensdb::Camera *camera = lensdb::findCamera(db, info.make, info.model);
  out = LensChoices{};
  out.crop = camera ? camera->crop : 0.0f;
  out.focal = static_cast<float>(info.focalLength);
  out.aperture = static_cast<float>(info.fNumber);
  out.lenses = lensdb::candidates(db, camera, info.lens, out.focal);
  if (out.lenses.empty()) {
    error = "No lens in the database fits this camera and focal length";
    return false;
  }
  return true;
}

// False with a message for the status line when no profile can be made.
inline bool lensProfileFor(const std::string &path, LensProfile &out, std::string &error) {
  exif::PhotoInfo info;
  if (!readCaptureInfo(path, info)) {
    error = "No camera data here (JPEG, TIFF, WebP or RAW): choose the lens by hand";
    return false;
  }
  const lensdb::Database &db = lensDatabase();
  if (db.empty()) {
    error = "No lens database (build with LITEROOM_LENS_DB=ON)";
    return false;
  }
  const lensdb::Camera *camera = lensdb::findCamera(db, info.make, info.model);
  if (!camera) {
    error = "Camera not in the lens database: " + info.make + " " + info.model;
    return false;
  }
  const lensdb::Lens *lens = lensdb::findLens(db, *camera, info.lens);
  if (!lens) {
    error = info.lens.empty() ? std::string("The picture does not name its lens")
                              : "Lens not in the database: " + info.lens;
    return false;
  }
  if (!lensdb::makeProfile(*lens, camera->crop, static_cast<float>(info.focalLength),
                           static_cast<float>(info.fNumber), out)) {
    error = "No calibration data for this lens at this focal length";
    return false;
  }
  return true;
}
