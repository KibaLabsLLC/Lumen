// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/enterprise/connectors/core/cloud_content_scanning/files_request_handler_base.h"

#include "base/metrics/histogram_functions.h"
#include "base/notreached.h"
#include "base/strings/strcat.h"
#include "base/task/bind_post_task.h"
#include "components/enterprise/connectors/core/cloud_content_scanning/deep_scanning_utils.h"
#include "components/enterprise/connectors/core/common.h"
#include "components/enterprise/connectors/core/features.h"
#include "components/enterprise/connectors/core/reporting_constants.h"
#include "components/enterprise/connectors/core/reporting_event_router.h"

  BinaryUploadRequest* request_ptr = request.get();
  if (request->digest().empty() && request->register_on_got_hash_callback_) {
    // The hash is still being computed for this request. Keep the request alive
    // in a DoNothing callback so the hash can be used for reporting. Register
    // it as a task so that it doesn't delete itself while OnGotHash is running.
    std::move(request_ptr->register_on_got_hash_callback_)
        .Run(true, base::BindPostTaskToCurrentDefault(
                       static_cast<enterprise_connectors::OnGotHashCallback>(
                           base::DoNothingWithBoundArgs(std::move(request)))));
  }
  request_ptr->FinishRequest(result,
                             enterprise_connectors::ContentAnalysisResponse());
}

void FilesRequestHandlerBase::UploadFileForDeepScanning(
    ScanRequestUploadResult result,
    const base::FilePath& path,
    std::unique_ptr<BinaryUploadRequest> request) {
  BinaryUploadService* upload_service = GetBinaryUploadService();
  if (upload_service) {
    upload_service->MaybeUploadForDeepScanning(std::move(request));
  }
}

void FilesRequestHandlerBase::FileRequestCallback(
    size_t index,
    ScanRequestUploadResult upload_result,
    enterprise_connectors::ContentAnalysisResponse response) {
  // Remember to send an ack for this response.  It's possible for the response
  // to be empty and have no request token.  This may happen if Chrome decides
  // to allow the file without uploading with the binary upload service.  For
  // example, zero length files.
  if (upload_result == ScanRequestUploadResult::kSuccess &&
      response.has_request_token()) {
    AddRequestTokenToAckFinalAction(response.request_token(),
                                    GetAckFinalAction(response));
  }

  if (upload_result == ScanRequestUploadResult::kTooManyRequests) {
    if (!throttled_) {
      if (auto prefix = AccessPointToUmaHistogramPrefix(access_point());
          !prefix.empty()) {
        base::UmaHistogramBoolean(prefix + ".Throttled", true);
      }
    }
    throttled_ = true;
  }

  const auto& analysis_settings = content_analysis_info()->settings();
  RequestHandlerResult request_handler_result =
      CalculateRequestHandlerResult(analysis_settings, upload_result, response);
  delegate_->UpdateRequestHandlerResult(index, request_handler_result,
                                        response);
  ++file_result_count_;

  bool result_is_warning = request_handler_result.final_result ==
                           FinalContentAnalysisResult::WARNING;
  const FileInfo& file_info = delegate_->GetFileInfo(index);
  base::TimeTicks start_timestamp = delegate_->GetFileScanStartTime(index);

  if (start_timestamp == base::TimeTicks::Min()) {
    start_timestamp = upload_start_time();
  }

  RecordDeepScanMetrics(
      analysis_settings.cloud_or_local_settings.is_cloud_analysis(),
      access_point(), base::TimeTicks::Now() - start_timestamp, file_info.size,
      upload_result, response);

  MaybeReportDeepScanningVerdict(
      delegate_->GetReportingEventRouter(), content_analysis_info(),
      delegate_->GetSource(), delegate_->GetDestination(),
      delegate_->GetPath(index).AsUTF8Unsafe(), file_info.sha256_or_cb,
      file_info.mime_type, data_transfer_trigger(), content_transfer_method_,
      content_analysis_info()->GetContentAreaAccountEmail(), file_info.size,
      upload_result, response,
      CalculateEventResult(analysis_settings, request_handler_result.complies,
                           result_is_warning, upload_result));
  delegate_->MarkFileAsReported(index);

  DecrementCrashKey(ScanningCrashKey::PENDING_FILE_UPLOADS);

  delegate_->MaybeCompleteScanRequest();
}

void FilesRequestHandlerBase::FileRequestStartCallback(
    size_t index,
    const BinaryUploadRequest& request) {
  delegate_->SetFileScanStartTime(index);
}

size_t FilesRequestHandlerBase::file_result_count() const {
  return file_result_count_;
}

const std::string& FilesRequestHandlerBase::content_transfer_method() const {
  return content_transfer_method_;
}

}  // namespace enterprise_connectors
