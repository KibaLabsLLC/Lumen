// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "lumen/lumen_data_decoder_provider.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/location.h"

namespace kibaos {

LumenDataDecoderProvider::LumenDataDecoderProvider()
    : task_runner_(base::SequencedTaskRunner::GetCurrentDefault()) {
  data_decoder::ServiceProvider::Set(this);
}

LumenDataDecoderProvider::~LumenDataDecoderProvider() {
  if (data_decoder::ServiceProvider::Get() == this) {
    data_decoder::ServiceProvider::Set(nullptr);
  }
}

void LumenDataDecoderProvider::BindDataDecoderService(
    mojo::PendingReceiver<data_decoder::mojom::DataDecoderService> receiver) {
  if (!task_runner_->RunsTasksInCurrentSequence()) {
    task_runner_->PostTask(
        FROM_HERE,
        base::BindOnce(&LumenDataDecoderProvider::BindDataDecoderService,
                       weak_factory_.GetWeakPtr(), std::move(receiver)));
    return;
  }

  receivers_.Add(&service_, std::move(receiver));
}

}  // namespace kibaos
