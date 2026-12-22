// Half float and ImageHalf (engine/core/half.hpp, image_half.hpp).
#include "engine/core/image_half.hpp"

TEST_CASE("half: known values", "[half]") {
  CHECK(toHalf(1.0f).bits == 0x3C00);
  CHECK(toHalf(-2.0f).bits == 0xC000);
  CHECK(toHalf(65504.0f).bits == 0x7BFF);
  CHECK(toHalf(1.0e6f).bits == 0x7C00);
  CHECK(toFloat(Half{0x0001}) == 1.0f / 16777216.0f);
}

TEST_CASE("half: every non-NaN value survives a round trip, one at a time and by row", "[half]") {
  std::vector<Half> all;
  for (uint32_t b = 0; b < 65536; ++b)
    if (!((b & 0x7C00) == 0x7C00 && (b & 0x3FF)))
      all.push_back(Half{static_cast<uint16_t>(b)});
  std::vector<float> f(all.size());
  std::vector<Half> back(all.size());
  halfToFloatRow(all.data(), f.data(), all.size()); // F16C where the CPU has it
  floatToHalfRow(f.data(), back.data(), f.size());
  int bad = 0;
  for (size_t i = 0; i < all.size(); ++i)
    bad += f[i] != toFloat(all[i]) || back[i].bits != all[i].bits ||
           toHalf(f[i]).bits != all[i].bits;
  CHECK(bad == 0);
}

TEST_CASE("half: row and scalar rounding agree", "[half]") {
  std::vector<float> f;
  for (int i = -40000; i <= 40000; ++i)
    f.push_back(static_cast<float>(i) * 0.000137f);
  std::vector<Half> row(f.size());
  floatToHalfRow(f.data(), row.data(), f.size());
  int bad = 0;
  for (size_t i = 0; i < f.size(); ++i)
    bad += row[i].bits != toHalf(f[i]).bits;
  CHECK(bad == 0);
}

TEST_CASE("ImageHalf: size and identity", "[half]") {
  ImageHalf a(3, 2);
  CHECK(a.pixels.size() == 24);
  const ImageHalf b = a;
  CHECK(b.serial() != a.serial());
  CHECK(ImageHalf(-1, 5).empty());
}
