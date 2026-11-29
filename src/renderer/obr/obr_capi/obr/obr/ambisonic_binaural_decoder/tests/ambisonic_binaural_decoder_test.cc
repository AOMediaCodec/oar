/*
 * Copyright (c) 2025, Alliance for Open Media. All rights reserved
 *
 * This source code is subject to the terms of the BSD 3-Clause Clear License
 * and the Alliance for Open Media Patent License 1.0. If the BSD 3-Clause Clear
 * License was not distributed with this source code in the LICENSE file, you
 * can obtain it at www.aomedia.org/license/software-license/bsd-3-c-c. If the
 * Alliance for Open Media Patent License 1.0 was not distributed with this
 * source code in the PATENTS file, you can obtain it at
 * www.aomedia.org/license/patent.
 */

#include "obr/ambisonic_binaural_decoder/ambisonic_binaural_decoder.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "absl/log/absl_check.h"
#include "gtest/gtest.h"
#include "obr/ambisonic_binaural_decoder/fft_manager.h"
#include "obr/ambisonic_binaural_decoder/partitioned_fft_filter.h"
#include "obr/audio_buffer/audio_buffer.h"
#include "obr/common/ambisonic_utils.h"
#include "obr/common/constants.h"

namespace obr {

namespace {

const size_t kNumFirstOrderAmbisonicChannels = 4;

/*!\brief Generates sample audio data where the first sample is 0 and each
 * consecutive sample is incremented by 0.001. Then it moves to the next channel
 * and continues to increment the samples.
 */
std::vector<std::vector<float>> GenerateAudioData(size_t num_channels,
                                                  size_t num_samples) {
  std::vector<std::vector<float>> input_data(num_channels,
                                             std::vector<float>(num_samples));
  float sample_value = 0.0f;
  const float increment = 0.001f;
  for (size_t channel = 0; channel < num_channels; ++channel) {
    for (size_t sample = 0; sample < num_samples; ++sample) {
      input_data[channel][sample] = sample_value;
      sample_value += increment;
    }
  }
  return input_data;
}

// Converts left ear SH-HRIRs to right ear SH-HRIRs assuming that the head is
// symmetrical.
void ConvertLeftToRightHrirs(const AudioBuffer& sh_hrirs_L,
                             AudioBuffer* sh_hrirs_R) {
  ABSL_CHECK_EQ(sh_hrirs_L.num_channels(), sh_hrirs_R->num_channels());
  ABSL_CHECK_EQ(sh_hrirs_L.num_frames(), sh_hrirs_R->num_frames());
  for (size_t channel = 0; channel < sh_hrirs_L.num_channels(); ++channel) {
    const int degree = GetPeriphonicAmbisonicDegreeForChannel(channel);
    for (size_t sample = 0; sample < sh_hrirs_L.num_frames(); ++sample) {
      if (degree < 0) {
        (*sh_hrirs_R)[channel][sample] = -sh_hrirs_L[channel][sample];
      } else {
        (*sh_hrirs_R)[channel][sample] = sh_hrirs_L[channel][sample];
      }
    }
  }
}

// Number of frames in each audio input/output buffer.
const size_t kFramesPerBuffer = 18;

// Tests whether binaural docoding of Ambisonic input using short HRIR filters
// (shorter than the number of frames per buffer) gives correct results.
TEST(AmbisonicBinauralDecoderTest, ShortFilterTest) {
  const std::vector<std::vector<float>> kInputData =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer);
  const std::vector<float> kExpectedOutputLeft = {
      0.0042840000f, 0.0087780003f, 0.013486000f, 0.018412000f, 0.023560001f,
      0.028934000f,  0.034538001f,  0.040376000f, 0.046452001f, 0.052770000f,
      0.059333999f,  0.066147998f,  0.073215999f, 0.080541998f, 0.088129997f,
      0.095983997f,  0.10410800f,   0.10638600f};
  const std::vector<float> kExpectedOutputRight = {
      0.0036720000f, 0.0074840002f, 0.011438000f, 0.015536000f, 0.019780001f,
      0.024172001f,  0.028713999f,  0.033408001f, 0.038256001f, 0.043260001f,
      0.048422001f,  0.053743999f,  0.059227999f, 0.064875998f, 0.070689999f,
      0.076672003f,  0.082823999f,  0.084252000f};
  const std::vector<std::vector<float>> kHrirDataShort =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer - 1);

  AudioBuffer sh_hrirs_L(kHrirDataShort.size(), kHrirDataShort[0].size());
  sh_hrirs_L = kHrirDataShort;

  // Transform left ear SH-HRIRS to right ear ones.
  AudioBuffer sh_hrirs_R(kHrirDataShort.size(), kHrirDataShort[0].size());
  ConvertLeftToRightHrirs(sh_hrirs_L, &sh_hrirs_R);

  AudioBuffer input(kInputData.size(), kInputData[0].size());
  input = kInputData;

  AudioBuffer output(kNumStereoChannels, kInputData[0].size());
  output.Clear();

  FftManager fft_manager(kFramesPerBuffer);
  AmbisonicBinauralDecoder decoder(sh_hrirs_L, sh_hrirs_R, kFramesPerBuffer,
                                   &fft_manager);
  decoder.ProcessAudioBuffer(input, &output);

  for (size_t sample = 0; sample < kFramesPerBuffer; ++sample) {
    EXPECT_NEAR(kExpectedOutputLeft[sample], output[0][sample], kEpsilonFloat);
    EXPECT_NEAR(kExpectedOutputRight[sample], output[1][sample], kEpsilonFloat);
  }
}

// Tests whether binaural docoding of Ambisonic input using HRIR filters
// with the same size as frames per buffer gives correct results.
TEST(AmbisonicBinauralDecoderTest, SameSizeFilterTest) {
  const std::vector<std::vector<float>> kInputData =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer);
  const std::vector<float> kExpectedOutputLeft = {
      0.0045360001f, 0.0092879999f, 0.014260001f, 0.019455999f, 0.024879999f,
      0.030536000f,  0.036428001f,  0.042560000f, 0.048935998f, 0.055560000f,
      0.062436000f,  0.069568001f,  0.076959997f, 0.084615998f, 0.092540003f,
      0.10073600f,   0.10920800f,   0.11796000f};
  const std::vector<float> kExpectedOutputRight = {
      0.0038880000f, 0.0079199998f, 0.012098000f, 0.016424000f, 0.020900000f,
      0.025528001f,  0.030309999f,  0.035248000f, 0.040344000f, 0.045600001f,
      0.051018000f,  0.056600001f,  0.062348001f, 0.068264000f, 0.074349999f,
      0.080608003f,  0.087040000f,  0.093648002f};
  const std::vector<std::vector<float>> kHrirDataSame =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer);

  AudioBuffer sh_hrirs_L(kHrirDataSame.size(), kHrirDataSame[0].size());
  sh_hrirs_L = kHrirDataSame;

  // Transform left ear SH-HRIRS to right ear ones.
  AudioBuffer sh_hrirs_R(kHrirDataSame.size(), kHrirDataSame[0].size());
  ConvertLeftToRightHrirs(sh_hrirs_L, &sh_hrirs_R);

  AudioBuffer input(kInputData.size(), kInputData[0].size());
  input = kInputData;

  AudioBuffer output(kNumStereoChannels, kInputData[0].size());
  output.Clear();

  FftManager fft_manager(kFramesPerBuffer);
  AmbisonicBinauralDecoder decoder(sh_hrirs_L, sh_hrirs_R, kFramesPerBuffer,
                                   &fft_manager);
  decoder.ProcessAudioBuffer(input, &output);

  for (size_t sample = 0; sample < kFramesPerBuffer; ++sample) {
    EXPECT_NEAR(kExpectedOutputLeft[sample], output[0][sample], kEpsilonFloat);
    EXPECT_NEAR(kExpectedOutputRight[sample], output[1][sample], kEpsilonFloat);
  }
}

// Tests whether binaural docoding of Ambisonic input using long HRIR filters
// (longer than the number of frames per buffer) gives correct results.
TEST(AmbisonicBinauralDecoderTest, LongSizeFilterTest) {
  const std::vector<std::vector<float>> kInputData =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer);
  const std::vector<float> kExpectedOutputLeft = {
      0.0047880001f, 0.0097980006f, 0.015034000f, 0.020500001f, 0.026200000f,
      0.032138001f,  0.038318001f,  0.044744000f, 0.051419999f, 0.058350001f,
      0.065537997f,  0.072987996f,  0.080704004f, 0.088689998f, 0.096950002f,
      0.10548800f,   0.11430800f,   0.12341400f};
  const std::vector<float> kExpectedOutputRight = {
      00.0041040001f, 0.0083560003f, 0.012758000f, 0.017312000f, 0.022020001f,
      0.026883999f,   0.031906001f,  0.037087999f, 0.042431999f, 0.047940001f,
      0.053613998f,   0.059455998f,  0.065467998f, 0.071652003f, 0.078010000f,
      0.084543996f,   0.091256000f,  0.098148003f};
  const std::vector<std::vector<float>> kHrirDataLong =
      GenerateAudioData(kNumFirstOrderAmbisonicChannels, kFramesPerBuffer + 1);

  AudioBuffer sh_hrirs_L(kHrirDataLong.size(), kHrirDataLong[0].size());
  sh_hrirs_L = kHrirDataLong;

  // Transform left ear SH-HRIRS to right ear ones.
  AudioBuffer sh_hrirs_R(kHrirDataLong.size(), kHrirDataLong[0].size());
  ConvertLeftToRightHrirs(sh_hrirs_L, &sh_hrirs_R);

  AudioBuffer input(kInputData.size(), kInputData[0].size());
  input = kInputData;

  AudioBuffer output(kNumStereoChannels, kInputData[0].size());
  output.Clear();

  FftManager fft_manager(kFramesPerBuffer);
  AmbisonicBinauralDecoder decoder(sh_hrirs_L, sh_hrirs_R, kFramesPerBuffer,
                                   &fft_manager);
  decoder.ProcessAudioBuffer(input, &output);

  for (size_t sample = 0; sample < kFramesPerBuffer; ++sample) {
    EXPECT_NEAR(kExpectedOutputLeft[sample], output[0][sample], kEpsilonFloat);
    EXPECT_NEAR(kExpectedOutputRight[sample], output[1][sample], kEpsilonFloat);
  }
}

// Fills `buffer` with repeatable noise in [-1, 1), scaled by `gain` and, when
// `decays` is set, by an envelope that falls across the buffer like a room
// response does.
void FillWithNoise(uint32_t seed, float gain, bool decays,
                   AudioBuffer* buffer) {
  uint32_t state = seed;
  for (size_t channel = 0; channel < buffer->num_channels(); ++channel) {
    for (size_t frame = 0; frame < buffer->num_frames(); ++frame) {
      state = state * 1664525u + 1013904223u;
      const float noise = static_cast<float>(state >> 8) / 8388608.0f - 1.0f;
      const float envelope =
          decays ? std::exp(-4.0f * static_cast<float>(frame) /
                            static_cast<float>(buffer->num_frames()))
                 : 1.0f;
      (*buffer)[channel][frame] = noise * gain * envelope;
    }
  }
}

// Decodes with one uniformly partitioned filter per input channel per ear, each
// transformed on its own. This is the plain form of the convolution that
// `AmbisonicBinauralDecoder` must reproduce.
class UniformlyPartitionedDecoder {
 public:
  UniformlyPartitionedDecoder(const AudioBuffer& sh_hrirs_L,
                              const AudioBuffer& sh_hrirs_R,
                              size_t frames_per_buffer, FftManager* fft_manager)
      : fft_manager_(fft_manager),
        freq_input_(kNumMonoChannels, fft_manager->GetFftSize()),
        filtered_input_(kNumMonoChannels, frames_per_buffer) {
    for (size_t channel = 0; channel < sh_hrirs_L.num_channels(); ++channel) {
      filters_L_.emplace_back(new PartitionedFftFilter(
          sh_hrirs_L.num_frames(), frames_per_buffer, fft_manager));
      filters_L_.back()->SetTimeDomainKernel(sh_hrirs_L[channel]);
      filters_R_.emplace_back(new PartitionedFftFilter(
          sh_hrirs_R.num_frames(), frames_per_buffer, fft_manager));
      filters_R_.back()->SetTimeDomainKernel(sh_hrirs_R[channel]);
    }
  }

  void ProcessAudioBuffer(const AudioBuffer& input, AudioBuffer* output) {
    output->Clear();
    for (size_t channel = 0; channel < input.num_channels(); ++channel) {
      fft_manager_->FreqFromTimeDomain(input[channel], &freq_input_[0]);
      filters_L_[channel]->Filter(freq_input_[0]);
      filters_L_[channel]->GetFilteredSignal(&filtered_input_[0]);
      (*output)[0] += filtered_input_[0];
      filters_R_[channel]->Filter(freq_input_[0]);
      filters_R_[channel]->GetFilteredSignal(&filtered_input_[0]);
      (*output)[1] += filtered_input_[0];
    }
  }

 private:
  FftManager* const fft_manager_;
  std::vector<std::unique_ptr<PartitionedFftFilter>> filters_L_, filters_R_;
  AudioBuffer freq_input_;
  AudioBuffer filtered_input_;
};

struct ConvolutionCase {
  size_t num_channels;
  size_t filter_size;
  size_t frames_per_buffer;
};

class AmbisonicBinauralDecoderConvolutionTest
    : public ::testing::TestWithParam<ConvolutionCase> {};

// Tests that the decoder renders the same audio as the plain form of the
// convolution, buffer for buffer, so that its non-uniform partitioning neither
// changes the result nor delays it. The cases cover each number of stages, a
// filter that ends part-way through a partition, and buffer sizes that are not
// powers of two.
TEST_P(AmbisonicBinauralDecoderConvolutionTest,
       MatchesUniformlyPartitionedConvolution) {
  const ConvolutionCase& test_case = GetParam();
  const size_t frames_per_buffer = test_case.frames_per_buffer;

  AudioBuffer sh_hrirs_L(test_case.num_channels, test_case.filter_size);
  AudioBuffer sh_hrirs_R(test_case.num_channels, test_case.filter_size);
  FillWithNoise(1, 0.2f, true, &sh_hrirs_L);
  FillWithNoise(2, 0.2f, true, &sh_hrirs_R);

  FftManager fft_manager(frames_per_buffer);
  UniformlyPartitionedDecoder reference(sh_hrirs_L, sh_hrirs_R,
                                        frames_per_buffer, &fft_manager);
  AmbisonicBinauralDecoder decoder(sh_hrirs_L, sh_hrirs_R, frames_per_buffer,
                                   &fft_manager);

  AudioBuffer input(test_case.num_channels, frames_per_buffer);
  AudioBuffer expected(kNumStereoChannels, frames_per_buffer);
  AudioBuffer output(kNumStereoChannels, frames_per_buffer);

  // Long enough for the whole filter to be heard several times over, then
  // silence for as long again, so that the tail is checked on its own.
  const size_t num_filter_buffers =
      (test_case.filter_size + frames_per_buffer - 1) / frames_per_buffer;
  const size_t num_noise_buffers = 3 * num_filter_buffers + 5;
  const size_t num_buffers = num_noise_buffers + num_filter_buffers + 5;
  float peak = 0.0f;
  float worst_difference = 0.0f;
  for (size_t buffer = 0; buffer < num_buffers; ++buffer) {
    if (buffer < num_noise_buffers) {
      FillWithNoise(static_cast<uint32_t>(100 + buffer), 1.0f, false, &input);
    } else {
      input.Clear();
    }
    reference.ProcessAudioBuffer(input, &expected);
    decoder.ProcessAudioBuffer(input, &output);
    for (size_t ear = 0; ear < kNumStereoChannels; ++ear) {
      for (size_t frame = 0; frame < frames_per_buffer; ++frame) {
        peak = std::max(peak, std::abs(expected[ear][frame]));
        worst_difference =
            std::max(worst_difference,
                     std::abs(expected[ear][frame] - output[ear][frame]));
      }
    }
  }

  // The two sum the same products in a different order, so they differ by
  // rounding: about 1e-6 of the peak, measured.
  EXPECT_GT(peak, 0.0f);
  EXPECT_LT(worst_difference, 1e-5f * peak);
}

INSTANTIATE_TEST_SUITE_P(
    FilterAndBufferSizes, AmbisonicBinauralDecoderConvolutionTest,
    ::testing::Values(
        // One stage: the filter is at most 8 buffers long.
        ConvolutionCase{4, 1, 32}, ConvolutionCase{4, 256, 128},
        ConvolutionCase{16, 256, 32}, ConvolutionCase{9, 300, 480},
        // Two stages.
        ConvolutionCase{4, 257, 32}, ConvolutionCase{16, 1000, 32},
        ConvolutionCase{4, 1025, 128},
        // Three stages: the filter is at least 32 buffers long.
        ConvolutionCase{4, 1024, 32}, ConvolutionCase{16, 2048, 32},
        ConvolutionCase{9, 2000, 32}, ConvolutionCase{4, 8192, 128},
        // Buffer sizes that are not powers of two.
        ConvolutionCase{4, 2000, 18}, ConvolutionCase{4, 4000, 100},
        ConvolutionCase{4, 8192, 441}));

}  // namespace

}  // namespace obr
