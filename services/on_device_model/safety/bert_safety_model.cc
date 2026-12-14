// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "services/on_device_model/safety/bert_safety_model.h"

#include "base/metrics/histogram_functions.h"
#include "base/timer/elapsed_timer.h"
#include "services/on_device_model/public/mojom/on_device_model.mojom.h"
#include "services/on_device_model/public/mojom/on_device_model_service.mojom.h"
#include "services/on_device_model/safety/bert_safety_op_resolver.h"
#include "services/on_device_model/safety/safety_util.h"
#include "third_party/tflite_support/src/tensorflow_lite_support/cc/task/text/nlclassifier/nl_classifier.h"
#include "third_party/tflite_support/src/tensorflow_lite_support/cc/task/text/proto/nl_classifier_options.pb.h"

namespace on_device_model {

BertSafetyModel::BertSafetyModel() = default;
BertSafetyModel::~BertSafetyModel() = default;

std::unique_ptr<BertSafetyModel> BertSafetyModel::Create(
    mojom::TextSafetyModelParamsPtr params) {
  auto bs_model = base::WrapUnique(new BertSafetyModel());
  bool has_model = false;
  // Language detection needs the translate component, which the desktop shell
  // does not have. Only the text safety model is supported.
  if (params->safety_model.IsValid()) {
    if (!bs_model->InitTextSafetyModel(std::move(params->safety_model))) {
      return nullptr;
    }
    has_model = true;
  }
  if (!has_model) {
    return nullptr;
  }
  return bs_model;
}

bool BertSafetyModel::InitTextSafetyModel(base::File model) {
  tflite::task::text::NLClassifierOptions options;
  auto* mutable_file_descriptor_meta = options.mutable_base_options()
                                           ->mutable_model_file()
                                           ->mutable_file_descriptor_meta();
#if BUILDFLAG(IS_WIN)
  mutable_file_descriptor_meta->set_handle(
      reinterpret_cast<uint64_t>(model.GetPlatformFile()));
#else
  mutable_file_descriptor_meta->set_fd(model.GetPlatformFile());
#endif

  options.mutable_base_options()
      ->mutable_compute_settings()
      ->mutable_tflite_settings()
      ->mutable_cpu_settings()
      ->set_num_threads(-1);  // Use default num_threads.

  auto maybe_nl_classifier =
      tflite::task::text::nlclassifier::NLClassifier::CreateFromOptions(
          std::move(options), std::make_unique<BertSafetyOpResolver>());
  if (maybe_nl_classifier.ok()) {
    loaded_bert_model_ = std::move(maybe_nl_classifier.value());
  }

  return static_cast<bool>(loaded_bert_model_);
}
void BertSafetyModel::StartSession(
    mojo::PendingReceiver<mojom::TextSafetySession> session) {
  sessions_.Add(this, std::move(session));
}

void BertSafetyModel::ClassifyTextSafety(const std::string& text,
                                         ClassifyTextSafetyCallback callback) {
  std::move(callback).Run(ClassifyTextSafety(text));
}

void BertSafetyModel::DetectLanguage(const std::string& text,
                                     DetectLanguageCallback callback) {
  std::move(callback).Run(DetectLanguage(text));
}

void BertSafetyModel::Clone(
    mojo::PendingReceiver<mojom::TextSafetySession> session) {
  StartSession(std::move(session));
}

mojom::SafetyInfoPtr BertSafetyModel::ClassifyTextSafety(
    const std::string& text) {
  if (!loaded_bert_model_) {
    return nullptr;
  }

  base::ElapsedTimer timer;
  auto status_or_result = loaded_bert_model_->ClassifyText(text);
  if (absl::IsCancelled(status_or_result.status()) || !status_or_result.ok()) {
    return nullptr;
  }
  base::UmaHistogramTimes(
      "OptimizationGuide.GeneralizedSafetyChecker.ExecutionTime",
      timer.Elapsed());

  auto safety_info = mojom::SafetyInfo::New();
  safety_info->class_scores.reserve(status_or_result->size());

  for (auto& category : *status_or_result) {
    safety_info->class_scores.push_back(category.score);
  }

  return safety_info;
}

mojom::LanguageDetectionResultPtr BertSafetyModel::DetectLanguage(
    std::string_view text) {
  // Language detection is not available without the translate component.
  return nullptr;
}

}  // namespace on_device_model
