// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef SERVICES_ON_DEVICE_MODEL_SAFETY_BERT_SAFETY_OP_RESOLVER_H_
#define SERVICES_ON_DEVICE_MODEL_SAFETY_BERT_SAFETY_OP_RESOLVER_H_

#include "third_party/tflite/src/tensorflow/lite/kernels/builtin_op_resolver.h"

namespace on_device_model {

// TFLite Op Resolver for the Bert Safety model.
class BertSafetyOpResolver : public tflite::ops::builtin::BuiltinOpResolver {
 public:
  BertSafetyOpResolver();
};

}  // namespace on_device_model

#endif  // SERVICES_ON_DEVICE_MODEL_SAFETY_BERT_SAFETY_OP_RESOLVER_H_
