// Copyright 2025 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/enterprise/connectors/core/cloud_content_scanning/resumable_uploader.h"

#include <memory>

#include "base/base64.h"
#include "base/files/file_path.h"
#include "base/functional/bind.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/metrics/histogram_functions.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/task/bind_post_task.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "components/enterprise/connectors/core/features.h"
#include "components/file_access/scoped_file_access_delegate.h"
#include "components/safe_browsing/core/common/utils.h"
#include "net/http/http_status_code.h"
#include "net/traffic_annotation/network_traffic_annotation.h"
#include "services/network/public/cpp/resource_request.h"
#include "services/network/public/cpp/shared_url_loader_factory.h"
#include "services/network/public/cpp/simple_url_loader.h"
#include "services/network/public/mojom/url_response_head.mojom.h"

  url_loader_ = network::SimpleURLLoader::Create(std::move(resource_request),
                                                 traffic_annotation_);
  url_loader_->SetAllowHttpErrorResults(true);
  url_loader_->AttachStringForUpload(base::StrCat({metadata_, "\r\n"}),
                                     kMetadataContentType);
  url_loader_->DownloadToStringOfUnboundedSizeUntilCrashAndDie(
      url_loader_factory_.get(),
      base::BindOnce(&ResumableUploadRequest::OnMetadataUploadCompleted,
                     weak_factory_.GetWeakPtr(), base::TimeTicks::Now()));
}

void ResumableUploadRequest::MaybeSendHashAndFinish(
    size_t upload_offset,
    int net_error,
    int response_code,
    std::optional<std::string> response_body) {
  if (file_hash_computation_is_async_) {
    CHECK(!upload_url_.empty());
    MaybeRunVerdictReceivedCallback(net_error, response_code,
                                    std::move(response_body));

    auto request = std::make_unique<network::ResourceRequest>();
    request->method = "POST";
    request->url = GURL(upload_url_);
    // Sending hash is always the final request.
    request->headers.SetHeader(kUploadCommandHeader, kCommandUploadFinalize);
    request->headers.SetHeader(kUploadOffsetHeader,
                               base::NumberToString(upload_offset));
    std::move(register_on_got_hash_callback_)
        .Run(base::BindOnce(&ResumableUploadRequest::SendHashNow,
                            weak_factory_.GetWeakPtr(), std::move(request)));
  } else {
    Finish(net_error, response_code, std::move(response_body));
  }
}

void ResumableUploadRequest::Finish(int net_error,
                                    int response_code,
                                    std::optional<std::string> response_body) {
  AssertCalledOnUIThread();
  if (!histogram_suffix_.empty()) {
    std::string histogram = base::StrCat(
        {"SafeBrowsing.ResumableUploader.NetworkResult.", histogram_suffix_});
    RecordHttpResponseOrErrorCode(histogram.c_str(), net_error, response_code);
  }

  // The callback may have been invoked when the metadata verdict was received
  // with the CEP header, to unblock the user initiate an async upload.
  MaybeRunVerdictReceivedCallback(net_error, response_code,
                                  response_body.value_or(""));

  // If no other codepath has, ensure content_uploaded_callback_ isn't called
  // until the hash is ready, since the object may be destroyed when the
  // uploaded callback is run.
  if (register_on_got_hash_callback_) {
    std::move(register_on_got_hash_callback_)
        .Run(base::IgnoreArgs<std::string>(
            std::move(content_uploaded_callback_)));
  } else {
    std::move(content_uploaded_callback_).Run();
  }
}

void ResumableUploadRequest::SendHashNow(
    std::unique_ptr<network::ResourceRequest> request,
    std::string hash) {
  if (hash.empty()) {
    // Hash computation failed, so finish by indicating no upload occurred.
    Finish(url_loader_->NetError(), 0, std::nullopt);
    return;
  }
  DCHECK(data_source_ == FILE && !hash.empty() &&
         std::ranges::all_of(hash, base::IsHexDigit<char>));
  request->headers.SetHeader(kUploadHashHeader, hash);
  url_loader_ =
      network::SimpleURLLoader::Create(std::move(request), traffic_annotation_);
  url_loader_->SetAllowHttpErrorResults(true);
  url_loader_->DownloadToStringOfUnboundedSizeUntilCrashAndDie(
      url_loader_factory_.get(),
      base::BindOnce(&ResumableUploadRequest::OnSendHashCompleted,
                     weak_factory_.GetWeakPtr()));
}

void ResumableUploadRequest::OnSendHashCompleted(
    std::optional<std::string> response_body) {
  AssertCalledOnUIThread();
  int response_code = 0;
  if (url_loader_->ResponseInfo() && url_loader_->ResponseInfo()->headers) {
    response_code = url_loader_->ResponseInfo()->headers->response_code();
  }
  Finish(url_loader_->NetError(), response_code, std::move(response_body));
}

void ResumableUploadRequest::SendContentSoon() {
  CHECK(!upload_url_.empty());
  auto request = std::make_unique<network::ResourceRequest>();
  request->method = "POST";
  request->url = GURL(upload_url_);
  // If hash computation is synchronous, this is the final request.
  request->headers.SetHeader(
      kUploadCommandHeader,
      file_hash_computation_is_async_ ? "upload" : kCommandUploadFinalize);
  request->headers.SetHeader(kUploadOffsetHeader, "0");

  // TODO(crbug.com/322005992): Add retry logics.
  switch (data_source_) {
    case FILE:
      file_access::RequestFilesAccessForSystem(
          {path_},
          base::BindOnce(&ResumableUploadRequest::CreateDatapipe,
                         weak_factory_.GetWeakPtr(), std::move(request)));
      break;
    case PAGE:
      OnDataPipeCreated(std::move(request),
                        ConnectorDataPipeGetter::CreateResumablePipeGetter(
                            std::move(page_region_)));
      break;
    // Resumable uploads are used for pasted images, which are handled as string
    // data. Using resumable uploads for pasted images is enabled by the
    // `enterprise_connectors::kDlpScanPastedImages` feature flag. Text pastes
    // use multipart uploads.
    case IMAGE:
    case STRING:
    case NETWORK_REQUEST:
      SendContentNow(std::move(request));
      break;
    default:
      NOTREACHED();
  }
}

void ResumableUploadRequest::CreateDatapipe(
    std::unique_ptr<network::ResourceRequest> request,
    file_access::ScopedFileAccess file_access) {
  scoped_file_access_ =
      std::make_unique<file_access::ScopedFileAccess>(std::move(file_access));
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE, {base::TaskPriority::USER_VISIBLE, base::MayBlock()},
      base::BindOnce(&ConnectorDataPipeGetter::CreateResumablePipeGetterForPath,
                     path_, is_obfuscated_),
      base::BindOnce(&ResumableUploadRequest::OnDataPipeCreated,
                     weak_factory_.GetWeakPtr(), std::move(request)));
}

void ResumableUploadRequest::OnDataPipeCreated(
    std::unique_ptr<network::ResourceRequest> request,
    std::unique_ptr<ConnectorDataPipeGetter> data_pipe_getter) {
  scoped_file_access_.reset();
  if (!data_pipe_getter) {
    // TODO(329293309): Replace with meaningful net_error value since 0 does not
    // indicate an error.
    Finish(0, 0, std::nullopt);
    return;
  }

  data_pipe_getter_ = std::move(data_pipe_getter);
  SendContentNow(std::move(request));
}

void ResumableUploadRequest::SendContentNow(
    std::unique_ptr<network::ResourceRequest> request) {
  // `data_pipe_getter_` is null for STRING requests, which are handled by
  // attaching the string data directly to the URL loader. For FILE and PAGE
  // requests, `data_pipe_getter_` will be non-null.
  if (data_pipe_getter_) {
    mojo::PendingRemote<network::mojom::DataPipeGetter> data_pipe_getter;
    data_pipe_getter_->Clone(data_pipe_getter.InitWithNewPipeAndPassReceiver());
    request->request_body = new network::ResourceRequestBody();
    request->request_body->AppendDataPipe(std::move(data_pipe_getter));
  } else if (request_body_) {
    request->request_body = request_body_;
  }

  url_loader_ =
      network::SimpleURLLoader::Create(std::move(request), traffic_annotation_);
  url_loader_->SetAllowHttpErrorResults(true);

  if (data_source_ == IMAGE || data_source_ == STRING) {
    DCHECK(!data_pipe_getter_);
    DCHECK(!request_body_);
    url_loader_->AttachStringForUpload(
        data_, data_source_ == IMAGE ? kImageContentType : kUploadContentType);
  }

  url_loader_->DownloadToStringOfUnboundedSizeUntilCrashAndDie(
      url_loader_factory_.get(),
      base::BindOnce(&ResumableUploadRequest::OnSendContentCompleted,
                     weak_factory_.GetWeakPtr(), base::TimeTicks::Now()));
}

void ResumableUploadRequest::OnMetadataUploadCompleted(
    base::TimeTicks start_time,
    std::optional<std::string> response_body) {
  AssertCalledOnUIThread();
  scan_type_ = METADATA_ONLY;
  base::UmaHistogramCustomTimes(
      base::StrCat({"Enterprise.ResumableRequest.MetadataCheck.",
                    GetRequestType(), ".Duration"}),
      base::TimeTicks::Now() - start_time, base::Milliseconds(1),
      base::Minutes(6), 50);
  int response_code = 0;
  if (!url_loader_->ResponseInfo() || !url_loader_->ResponseInfo()->headers) {
    // TODO(b/322005992): Add retry logics.
    Finish(url_loader_->NetError(), response_code, std::move(response_body));
    return;
  }

  auto headers = url_loader_->ResponseInfo()->headers;
  // If there is an error or if no content upload is required,
  // CanUploadContent() returns false. Otherwise, it sets upload_url_.
  response_code = headers->response_code();
  if (!CanUploadContent(headers)) {
    Finish(url_loader_->NetError(), response_code, std::move(response_body));
    return;
  }

  if (!force_sync_upload_ && headers->HasHeader(kUploadIntermediateHeader)) {
    response_body = headers->GetNormalizedHeader(kUploadIntermediateHeader);

    std::string output;
    bool is_decoded = base::Base64Decode(response_body.value(), &output);

    if (output.empty() || !is_decoded) {
      MaybeSendHashAndFinish(/*upload_offset=*/0, net::ERR_FAILED,
                             net::HTTP_BAD_REQUEST, std::nullopt);
      return;
    }

    scan_type_ = ASYNC;
    MaybeRunVerdictReceivedCallback(url_loader_->NetError(), response_code,
                                    std::move(output));
  }

  // If chrome is being told to upload the content but the content is too large
  // or is encrypted and encrypted file upload is not enabled, stop now and
  // maybe upload the hash. If the verdict was delivered from an intermediate
  // header, it had already been callbacked above and this FAILED result will
  // not be used.
  if (get_data_result_ == ScanRequestUploadResult::kFileTooLarge ||
      (get_data_result_ == ScanRequestUploadResult::kFileEncrypted &&
       !ShouldUploadEncryptedFile())) {
    MaybeSendHashAndFinish(/*upload_offset=*/0, net::ERR_FAILED,
                           net::HTTP_BAD_REQUEST, std::move(response_body));
    return;
  }

  SendContentSoon();
}

void ResumableUploadRequest::MaybeRunVerdictReceivedCallback(
    int net_error,
    int response_code,
    std::optional<std::string> response_body) {
  if (!verdict_received_callback_.is_null()) {
    std::move(verdict_received_callback_)
        .Run(/*success=*/IsSuccess(net_error, response_code), response_code,
             response_body.value_or(""));
  }
}

bool ResumableUploadRequest::CanUploadContent(
    const scoped_refptr<net::HttpResponseHeaders>& headers) {
  if (headers->response_code() != net::HTTP_OK) {
    return false;
  }
  std::optional<std::string> upload_status =
      headers->GetNormalizedHeader(kUploadStatusHeader);
  if (!upload_status || !headers->HasHeader(kUploadUrlHeader)) {
    return false;
  }

  bool is_active = base::EqualsCaseInsensitiveASCII(
      upload_status.value_or(std::string()), "active");
  if (is_active && upload_url_.empty()) {
    upload_url_ = headers->GetNormalizedHeader(kUploadUrlHeader).value();
  }
  return is_active;
}

bool ResumableUploadRequest::ShouldUploadEncryptedFile() {
  return base::FeatureList::IsEnabled(kEnableEncryptedFileUpload) &&
         scan_type_ == ASYNC;
}

}  // namespace enterprise_connectors
