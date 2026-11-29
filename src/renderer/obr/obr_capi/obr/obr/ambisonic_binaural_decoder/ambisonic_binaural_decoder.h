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

#ifndef OBR_AMBISONIC_BINAURAL_DECODER_H_
#define OBR_AMBISONIC_BINAURAL_DECODER_H_

#include <cstddef>
#include <memory>
#include <vector>

#include "obr/ambisonic_binaural_decoder/fft_manager.h"
#include "obr/audio_buffer/audio_buffer.h"
#include "pffft.h"

// This code is forked from Resonance Audio's `ambisonic_binaural_decoder.h`.
namespace obr {

/*!\brief Decodes an Ambisonic sound field, of an arbitrary order, to binaural
 * audio by performing convolution in the spherical harmonics domain.
 */
class AmbisonicBinauralDecoder {
 public:
  /*!\brief Constructs an `AmbisonicBinauralDecoder` from an `AudioBuffer`
   * containing spherical harmonic representation of HRIRs. The order of
   * spherical harmonic-encoded HRIRs (hence the number of channels) must match
   * the order of the Ambisonic sound field input.
   *
   * \param sh_hrirs_L `AudioBuffer` containing time-domain spherical harmonic
   * encoded left ear HRIR/BRIR filters.
   * \param sh_hrirs_R `AudioBuffer` containing time-domain spherical harmonic
   * encoded right ear HRIR/BRIR filters.
   * \param frames_per_buffer Number of frames in each input/output buffer.
   * \param fft_manager Pointer to a manager to perform FFT transformations.
   */
  AmbisonicBinauralDecoder(const AudioBuffer& sh_hrirs_L,
                           const AudioBuffer& sh_hrirs_R,
                           size_t frames_per_buffer, FftManager* fft_manager);

  /*!\brief Processes an Ambisonic sound field input and outputs a binaurally
   * decoded 2-channel buffer.
   *
   * \param input Input buffer to be processed.
   * \param output Pointer to a 2-channel output buffer.
   */
  void ProcessAudioBuffer(const AudioBuffer& input, AudioBuffer* output);

 private:
  // The convolution is partitioned non-uniformly: the head of each filter runs
  // at the buffer size, so the decoder adds no latency, and the tail runs in
  // longer blocks that are transformed less often. A stage is one block size.
  struct Stage {
    Stage() = default;
    Stage(const Stage&) = delete;
    Stage& operator=(const Stage&) = delete;
    ~Stage();

    // Frames consumed per transform; a multiple of `frames_per_buffer_`.
    size_t block_size = 0;
    size_t fft_size = 0;
    size_t num_partitions = 0;
    // Where this stage's result starts, in frames from the start of the buffer
    // being processed when the stage runs.
    size_t output_offset = 0;
    // Frames of the current block gathered so far.
    size_t num_frames_gathered = 0;
    // Slot in `input_spectra` holding the newest block.
    size_t front = 0;
    float inverse_fft_scale = 0.0f;
    PFFFT_Setup* fft = nullptr;
    // Zero-padded time-domain block being gathered, one channel per input.
    AudioBuffer input_block;
    // The last `num_partitions` input spectra of each input channel, at
    // `channel * num_partitions + slot`.
    AudioBuffer input_spectra;
    // Filter partition spectra, at `channel * num_partitions + partition`.
    AudioBuffer kernels_L, kernels_R;
  };

  void AddStage(const AudioBuffer& sh_hrirs_L, const AudioBuffer& sh_hrirs_R,
                size_t block_size, size_t first_tap, size_t num_partitions);
  void RunStage(Stage* stage);
  void AccumulateOutput(size_t ear, size_t offset, const float* source,
                        size_t num_frames);

  const size_t frames_per_buffer_;
  const size_t num_channels_;

  std::vector<std::unique_ptr<Stage>> stages_;

  // Frequency-domain sum over all channels and partitions, one channel per ear.
  AudioBuffer accumulator_;
  // Inverse transform of `accumulator_`, and the transforms' work area.
  AudioBuffer time_scratch_;

  // Rendered frames not yet returned, one ring per ear. Its size is a power of
  // two, and `output_read_` is the frame the next buffer starts at.
  AudioBuffer output_ring_;
  size_t output_ring_mask_ = 0;
  size_t output_read_ = 0;
};

}  // namespace obr

#endif  // OBR_AMBISONIC_BINAURAL_DECODER_H_
