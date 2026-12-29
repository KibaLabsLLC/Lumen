// Copyright 2026 The KibaOS Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef LUMEN_LUMEN_DATA_DECODER_PROVIDER_H_
#define LUMEN_LUMEN_DATA_DECODER_PROVIDER_H_

#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/task/sequenced_task_runner.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/receiver_set.h"
#include "services/data_decoder/data_decoder_service.h"
#include "services/data_decoder/public/cpp/service_provider.h"
#include "services/data_decoder/public/mojom/data_decoder_service.mojom.h"

namespace kibaos {

// Hosts the data_decoder service inside the LDE process. Chrome's browser
// process starts this service for Ash; LDE has no browser process, so Ash's
// image decoding (the wallpaper, for example) needs this provider instead.
// Install it before ash::Shell is created and keep it alive until the shell is
// destroyed.
class LumenDataDecoderProvider : public data_decoder::ServiceProvider {
 public:
  LumenDataDecoderProvider();

  LumenDataDecoderProvider(const LumenDataDecoderProvider&) = delete;
  LumenDataDecoderProvider& operator=(const LumenDataDecoderProvider&) = delete;

  ~LumenDataDecoderProvider() override;

 private:
  // data_decoder::ServiceProvider:
  void BindDataDecoderService(
      mojo::PendingReceiver<data_decoder::mojom::DataDecoderService> receiver)
      override;

  const scoped_refptr<base::SequencedTaskRunner> task_runner_;
  data_decoder::DataDecoderService service_;
  mojo::ReceiverSet<data_decoder::mojom::DataDecoderService> receivers_;
  base::WeakPtrFactory<LumenDataDecoderProvider> weak_factory_{this};
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_DATA_DECODER_PROVIDER_H_
