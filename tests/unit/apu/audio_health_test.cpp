/**
 * @file        tests/unit/apu/audio_health_test.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include "rex_test.h"

#include <array>
#include <chrono>
#include <random>
#include <string>
#include <vector>

#include "apu/audio_health.h"

namespace {

using Health = rex::apu::AudioHealth;
using Frame = std::array<rex::f32, rex::apu::kAudioFrameSamples>;

/** A minute of a title's sound, period by period: noise, or what the test puts in its place. */
struct Player {
  Health health;
  Health::Clock::time_point now{std::chrono::hours(1)};
  std::mt19937 random{1};
  std::vector<std::string> lines;

  Frame Noise(rex::f32 level = 0.1f) {
    std::uniform_real_distribution<rex::f32> d(-level, level);
    Frame f;
    for (rex::f32& v : f) {
      v = d(random);
    }
    return f;
  }
  void Play(const Frame& frame, bool had_frame = true, bool given = true) {
    health.Submitted(2, now);
    health.Mixed(frame, had_frame);
    std::array<rex::f32, 2 * rex::apu::kAudioChannelSamples> out{};
    if (given) {
      std::copy_n(frame.begin(), out.size(), out.begin());
    }
    health.Given(out, 2, now);
    now += std::chrono::microseconds(5333);
    for (std::string& line : health.Take(now)) {
      lines.push_back(std::move(line));
    }
  }
  void Play(int periods) {
    for (int i = 0; i < periods; ++i) {
      Play(Noise());
    }
  }
  int Count(std::string_view text) const {
    int n = 0;
    for (const std::string& line : lines) {
      n += line.find(text) != std::string::npos ? 1 : 0;
    }
    return n;
  }
};

}  // namespace

REX_TEST_CASE("the audio health log says where a hole is", "[apu]") {
  Player p;
  p.Play(20);
  p.Play(Frame{});  // the title's own silence, its frame there
  p.Play(20);
  p.Play(Frame{}, false);  // no frame came
  p.Play(20);
  p.Play(p.Noise(), true, false);  // the mix whole, the device given silence
  p.Play(20);
  REQUIRE(p.Count("in the title's own mix, its frames there") == 1);
  REQUIRE(p.Count("no frame came in time") == 1);
  REQUIRE(p.Count("in what the device was given") == 3);
}

REX_TEST_CASE("the audio health log finds dips and repeated blocks", "[apu]") {
  Player p;
  p.Play(20);
  p.Play(p.Noise(0.005f));
  p.Play(20);
  REQUIRE(p.Count("dip") == 2);  // in the mix and in what the device was given
  const Frame again = p.Noise();
  p.Play(again);
  p.Play(p.Noise());
  p.Play(again);
  p.Play(20);
  REQUIRE(p.Count("the same as one just before it") == 1);
}

REX_TEST_CASE("the audio health log takes a pause or a quiet passage for no cut", "[apu]") {
  Player p;
  p.Play(20);
  for (int i = 0; i < 200; ++i) {
    p.Play(Frame{});
  }
  p.Play(20);
  for (int i = 0; i < 30; ++i) {
    p.Play(p.Noise(0.0002f));
  }
  p.Play(20);
  REQUIRE(p.lines.empty());
}

REX_TEST_CASE("the audio health log counts every 30 s with sound", "[apu]") {
  Player p;
  p.Play(6000);
  REQUIRE(p.lines.size() == 1);
  REQUIRE(p.Count("0 holes with its frames there, 0 for want of a frame, 0 dips, 0 repeated") == 1);
  REQUIRE(p.Count(" periods with no frame (0.0 %), at most 0 ms of silence not made up") == 1);
  p.now += std::chrono::seconds(2);  // the title late
  p.Play(5000);
  REQUIRE(p.Count("the title gave no sound for 2005 ms") == 1);
}

REX_TEST_CASE("the audio health log counts a mix that comes too slowly all along", "[apu]") {
  Player p;
  for (int i = 0; i < 6000; ++i) {
    if (i % 3 == 2) {
      p.health.Mixed(Frame{}, false, 375);  // too close together to be holes
      p.now += std::chrono::microseconds(5333);
    } else {
      p.Play(p.Noise());
    }
  }
  REQUIRE(p.Count("a hole") == 0);
  REQUIRE(p.Count("periods with no frame (33.3 %), at most 2000 ms of silence not made up") == 1);
}
