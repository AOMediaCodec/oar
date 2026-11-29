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
#include <cstddef>
#include <memory>

#include "absl/log/absl_check.h"
#include "obr/ambisonic_binaural_decoder/fft_manager.h"
#include "obr/audio_buffer/audio_buffer.h"
#include "obr/common/constants.h"
#include "obr/common/misc_math.h"
#include "pffft.h"

namespace obr {

namespace {

// Each stage's block is this many times the block of the stage before it.
const size_t kStageBlockRatio = 4;

// Filters no longer than this many buffers are convolved in a single stage:
// a second stage costs more in transforms than it saves in partitions.
const size_t kMaxSingleStageBuffers = 8;

// A third stage pays for itself once the filter reaches this many buffers.
const size_t kMinThreeStageBuffers = 32;

// Longer transforms than this would need more work area than is worth
// holding, and would concentrate too much work in one buffer.
const size_t kMaxStageFftSize = 16384;

size_t StageFftSize(size_t block_size) {
  return std::max(NextPowTwo(block_size) * 2, FftManager::kMinFftSize);
}

size_t CeilDivide(size_t numerator, size_t denominator) {
  return (numerator + denominator - 1) / denominator;
}

}  // namespace

AmbisonicBinauralDecoder::Stage::~Stage() {
  if (fft != nullptr) {
    pffft_destroy_setup(fft);
  }
}

AmbisonicBinauralDecoder::AmbisonicBinauralDecoder(
    const AudioBuffer& sh_hrirs_L, const AudioBuffer& sh_hrirs_R,
    size_t frames_per_buffer, FftManager* fft_manager)
    : frames_per_buffer_(frames_per_buffer),
      num_channels_(sh_hrirs_L.num_channels()) {
  ABSL_CHECK_NE(fft_manager, nullptr);
  ABSL_CHECK_NE(frames_per_buffer, 0U);
  const size_t filter_size = sh_hrirs_L.num_frames();
  ABSL_CHECK_NE(num_channels_, 0U);
  ABSL_CHECK_NE(filter_size, 0U);
  ABSL_CHECK_EQ(sh_hrirs_R.num_channels(), num_channels_);
  ABSL_CHECK_EQ(sh_hrirs_R.num_frames(), filter_size);

  // A stage whose block is N frames can only produce output N frames after its
  // block started, so it must not hold filter taps earlier than N. With a
  // block ratio of 4, the first stage therefore holds taps [0, 4B), the second
  // [4B, 16B) and the third everything from 16B on, where B is the buffer size.
  const size_t second_block = frames_per_buffer_ * kStageBlockRatio;
  const size_t third_block = second_block * kStageBlockRatio;
  const bool has_second_stage =
      filter_size > frames_per_buffer_ * kMaxSingleStageBuffers &&
      StageFftSize(second_block) <= kMaxStageFftSize;
  const bool has_third_stage =
      has_second_stage &&
      filter_size >= frames_per_buffer_ * kMinThreeStageBuffers &&
      StageFftSize(third_block) <= kMaxStageFftSize;

  if (!has_second_stage) {
    AddStage(sh_hrirs_L, sh_hrirs_R, frames_per_buffer_, 0,
             CeilDivide(filter_size, frames_per_buffer_));
  } else {
    AddStage(sh_hrirs_L, sh_hrirs_R, frames_per_buffer_, 0, kStageBlockRatio);
    if (!has_third_stage) {
      AddStage(sh_hrirs_L, sh_hrirs_R, second_block, second_block,
               CeilDivide(filter_size - second_block, second_block));
    } else {
      AddStage(sh_hrirs_L, sh_hrirs_R, second_block, second_block,
               kStageBlockRatio - 1);
      AddStage(sh_hrirs_L, sh_hrirs_R, third_block, third_block,
               CeilDivide(filter_size - third_block, third_block));
    }
  }

  size_t max_fft_size = 0;
  size_t max_output_end = 0;
  for (const auto& stage : stages_) {
    max_fft_size = std::max(max_fft_size, stage->fft_size);
    max_output_end =
        std::max(max_output_end, stage->output_offset + 2 * stage->block_size);
  }
  accumulator_ = AudioBuffer(kNumBinauralChannels, max_fft_size);
  // Channel 0 receives the inverse transforms; channel 1 is the work area.
  time_scratch_ = AudioBuffer(kNumStereoChannels, max_fft_size);
  const size_t ring_size = NextPowTwo(max_output_end);
  output_ring_ = AudioBuffer(kNumBinauralChannels, ring_size);
  output_ring_.Clear();
  output_ring_mask_ = ring_size - 1;
}

void AmbisonicBinauralDecoder::AddStage(const AudioBuffer& sh_hrirs_L,
                                        const AudioBuffer& sh_hrirs_R,
                                        size_t block_size, size_t first_tap,
                                        size_t num_partitions) {
  ABSL_CHECK_NE(num_partitions, 0U);
  ABSL_CHECK_EQ(block_size % frames_per_buffer_, 0U);
  // See the constructor: a stage cannot hold taps earlier than its block,
  // except the first stage, whose block is the buffer itself.
  ABSL_CHECK(first_tap >= block_size || block_size == frames_per_buffer_);

  auto stage = std::make_unique<Stage>();
  stage->block_size = block_size;
  stage->fft_size = StageFftSize(block_size);
  stage->num_partitions = num_partitions;
  // The result of a block that ends with the current buffer starts `first_tap`
  // frames after the block started.
  stage->output_offset = first_tap + frames_per_buffer_ - block_size;
  stage->inverse_fft_scale = 1.0f / static_cast<float>(stage->fft_size);
  stage->fft = pffft_new_setup(static_cast<int>(stage->fft_size), PFFFT_REAL);
  ABSL_CHECK_NE(stage->fft, nullptr);
  stage->input_block = AudioBuffer(num_channels_, stage->fft_size);
  stage->input_block.Clear();
  stage->input_spectra =
      AudioBuffer(num_channels_ * num_partitions, stage->fft_size);
  stage->input_spectra.Clear();
  stage->kernels_L =
      AudioBuffer(num_channels_ * num_partitions, stage->fft_size);
  stage->kernels_R =
      AudioBuffer(num_channels_ * num_partitions, stage->fft_size);

  // Transform each partition of each filter once, here.
  AudioBuffer padded_partition(kNumStereoChannels, stage->fft_size);
  const size_t filter_size = sh_hrirs_L.num_frames();
  for (size_t ear = 0; ear < kNumBinauralChannels; ++ear) {
    const AudioBuffer& sh_hrirs = ear == 0 ? sh_hrirs_L : sh_hrirs_R;
    AudioBuffer& kernels = ear == 0 ? stage->kernels_L : stage->kernels_R;
    for (size_t channel = 0; channel < num_channels_; ++channel) {
      for (size_t partition = 0; partition < num_partitions; ++partition) {
        const size_t begin =
            std::min(first_tap + partition * block_size, filter_size);
        const size_t end = std::min(begin + block_size, filter_size);
        padded_partition[0].Clear();
        std::copy(sh_hrirs[channel].begin() + begin,
                  sh_hrirs[channel].begin() + end, padded_partition[0].begin());
        pffft_transform(stage->fft, padded_partition[0].begin(),
                        kernels[channel * num_partitions + partition].begin(),
                        padded_partition[1].begin(), PFFFT_FORWARD);
      }
    }
  }
  stages_.push_back(std::move(stage));
}

void AmbisonicBinauralDecoder::AccumulateOutput(size_t ear, size_t offset,
                                                const float* source,
                                                size_t num_frames) {
  float* ring = output_ring_[ear].begin();
  const size_t ring_size = output_ring_mask_ + 1;
  const size_t start = (output_read_ + offset) & output_ring_mask_;
  const size_t first_run = std::min(num_frames, ring_size - start);
  for (size_t i = 0; i < first_run; ++i) {
    ring[start + i] += source[i];
  }
  for (size_t i = first_run; i < num_frames; ++i) {
    ring[i - first_run] += source[i];
  }
}

void AmbisonicBinauralDecoder::RunStage(Stage* stage) {
  const size_t num_partitions = stage->num_partitions;
  float* work = time_scratch_[1].begin();

  // One forward transform per input channel, shared by both ears.
  for (size_t channel = 0; channel < num_channels_; ++channel) {
    pffft_transform(
        stage->fft, stage->input_block[channel].begin(),
        stage->input_spectra[channel * num_partitions + stage->front].begin(),
        work, PFFFT_FORWARD);
  }

  // Sum every channel and partition in the frequency domain, so that each ear
  // needs a single inverse transform.
  float* accumulator_L = accumulator_[0].begin();
  float* accumulator_R = accumulator_[1].begin();
  std::fill_n(accumulator_L, stage->fft_size, 0.0f);
  std::fill_n(accumulator_R, stage->fft_size, 0.0f);
  for (size_t channel = 0; channel < num_channels_; ++channel) {
    const size_t first = channel * num_partitions;
    for (size_t partition = 0; partition < num_partitions; ++partition) {
      // Partition p of the filter meets the block that arrived p blocks ago.
      const size_t slot = (stage->front + partition) % num_partitions;
      const float* spectrum = stage->input_spectra[first + slot].begin();
      pffft_zconvolve_accumulate(stage->fft, spectrum,
                                 stage->kernels_L[first + partition].begin(),
                                 accumulator_L, stage->inverse_fft_scale);
      pffft_zconvolve_accumulate(stage->fft, spectrum,
                                 stage->kernels_R[first + partition].begin(),
                                 accumulator_R, stage->inverse_fft_scale);
    }
  }
  stage->front = (stage->front + num_partitions - 1) % num_partitions;

  // A block convolved with a partition of the same length spans two blocks.
  float* time = time_scratch_[0].begin();
  for (size_t ear = 0; ear < kNumBinauralChannels; ++ear) {
    pffft_transform(stage->fft, accumulator_[ear].begin(), time, work,
                    PFFFT_BACKWARD);
    AccumulateOutput(ear, stage->output_offset, time, 2 * stage->block_size);
  }
}

void AmbisonicBinauralDecoder::ProcessAudioBuffer(const AudioBuffer& input,
                                                  AudioBuffer* output) {
  ABSL_CHECK_EQ(input.num_channels(), num_channels_);
  ABSL_CHECK_NE(output, nullptr);
  ABSL_CHECK_EQ(input.num_frames(), frames_per_buffer_);
  ABSL_CHECK_EQ(input.num_frames(), output->num_frames());
  ABSL_CHECK_EQ(output->num_channels(), kNumBinauralChannels);

  for (auto& stage : stages_) {
    for (size_t channel = 0; channel < num_channels_; ++channel) {
      std::copy_n(
          input[channel].begin(), frames_per_buffer_,
          stage->input_block[channel].begin() + stage->num_frames_gathered);
    }
    stage->num_frames_gathered += frames_per_buffer_;
    if (stage->num_frames_gathered == stage->block_size) {
      RunStage(stage.get());
      stage->num_frames_gathered = 0;
    }
  }

  // Return the frames that are now complete and free their place in the ring.
  const size_t ring_size = output_ring_mask_ + 1;
  const size_t first_run =
      std::min(frames_per_buffer_, ring_size - output_read_);
  for (size_t ear = 0; ear < kNumBinauralChannels; ++ear) {
    float* ring = output_ring_[ear].begin();
    float* destination = (*output)[ear].begin();
    std::copy_n(ring + output_read_, first_run, destination);
    std::fill_n(ring + output_read_, first_run, 0.0f);
    std::copy_n(ring, frames_per_buffer_ - first_run, destination + first_run);
    std::fill_n(ring, frames_per_buffer_ - first_run, 0.0f);
  }
  output_read_ = (output_read_ + frames_per_buffer_) & output_ring_mask_;
}

}  // namespace obr
