// Copyright 2019 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/autofill/core/browser/payments/credit_card_access_manager.h"

#include <stddef.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "base/check.h"
#include "base/check_deref.h"
#include "base/check_op.h"
#include "base/command_line.h"
#include "base/containers/linear_find.h"
#include "base/feature_list.h"
#include "base/functional/bind.h"
#include "base/functional/callback_forward.h"
#include "base/functional/callback_helpers.h"
#include "base/location.h"
#include "base/notreached.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/autofill/core/browser/data_manager/payments/payments_data_manager.h"
#include "components/autofill/core/browser/data_model/payments/credit_card.h"
#include "components/autofill/core/browser/form_import/form_data_importer.h"
#include "components/autofill/core/browser/form_import/payments/payments_form_data_importer.h"
#include "components/autofill/core/browser/foundations/autofill_client.h"
#include "components/autofill/core/browser/foundations/autofill_driver.h"
#include "components/autofill/core/browser/foundations/browser_autofill_manager.h"
#include "components/autofill/core/browser/metrics/form_events/credit_card_form_event_logger.h"
#include "components/autofill/core/browser/metrics/payments/better_auth_metrics.h"
#include "components/autofill/core/browser/metrics/payments/card_info_retrieval_enrolled_metrics.h"
#include "components/autofill/core/browser/metrics/payments/card_unmask_flow_metrics.h"
#include "components/autofill/core/browser/metrics/payments/mandatory_reauth_metrics.h"
#include "components/autofill/core/browser/payments/autofill_error_dialog_context.h"
#include "components/autofill/core/browser/payments/autofill_payments_feature_availability.h"
#include "components/autofill/core/browser/payments/card_unmask_challenge_option.h"
#include "components/autofill/core/browser/payments/credit_card_cvc_authenticator.h"
#include "components/autofill/core/browser/payments/credit_card_risk_based_authenticator.h"
#include "components/autofill/core/browser/payments/full_card_request.h"
#include "components/autofill/core/browser/payments/mandatory_reauth_manager.h"
#include "components/autofill/core/browser/payments/multiple_request_payments_network_interface.h"
#include "components/autofill/core/browser/payments/payments_autofill_client.h"
#include "components/autofill/core/browser/payments/payments_network_interface.h"
#include "components/autofill/core/browser/payments/payments_request_details.h"
#include "components/autofill/core/browser/payments/payments_util.h"
#include "components/autofill/core/browser/payments/payments_window_manager.h"
#include "components/autofill/core/browser/payments/virtual_card_enrollment_flow.h"
#include "components/autofill/core/browser/payments/virtual_card_enrollment_manager.h"
#include "components/autofill/core/browser/suggestions/payments/payments_suggestion_generator_util.h"
#include "components/autofill/core/browser/ui/payments/autofill_progress_ui_type.h"
#include "components/autofill/core/common/autofill_clock.h"
#include "components/autofill/core/common/autofill_payments_features.h"
#include "components/strings/grit/components_strings.h"
#include "ui/base/l10n/l10n_util.h"

namespace autofill {
namespace {

using CardInfoRetrievalEnrolledUnmaskResult =
    autofill_metrics::CardInfoRetrievalEnrolledUnmaskResult;
using PaymentsRpcCardType =
    payments::PaymentsAutofillClient::PaymentsRpcCardType;
using PaymentsRpcResult = payments::PaymentsAutofillClient::PaymentsRpcResult;
using Result =
    CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse::Result;
using ServerCardUnmaskFlowType = autofill_metrics::ServerCardUnmaskFlowType;
using ServerCardUnmaskResult = autofill_metrics::ServerCardUnmaskResult;

// Time to wait between multiple calls to GetUnmaskDetails().
constexpr auto kDelayForGetUnmaskDetails = base::Minutes(3);

// Suffix for server IDs in the cache indicating that a card is a virtual card.
constexpr char kVirtualCardIdentifier[] = "_vcn";

// Command line switch that, when set, makes RetrieveCreditCardForOpaqueToken
// return a mock card without communicating with a server.
constexpr char kUseMockOpaqueTokenCardSwitch[] = "use-mock-opaque-token-card";

// Returns whether card-on-device verification is enforced for server card
// unmasking. Always false on iOS, which never issues the GetUnmaskDetails()
// preflight call that the enforcement depends on.
bool IsCardOnDeviceVerificationEnforced() {
#if BUILDFLAG(IS_IOS)
  return false;
#else
  return base::FeatureList::IsEnabled(
      features::kAutofillEnableCardOnDeviceVerificationEnforcement);
#endif
}

bool IsEligibleForCardInfoRetrievalAuthentication(
    const CreditCard& card,
    const std::vector<CardUnmaskChallengeOption>& challenge_options) {
  if (card.card_info_retrieval_enrollment_state() !=
      CreditCard::CardInfoRetrievalEnrollmentState::kRetrievalEnrolled) {
    return false;
  }

  if (challenge_options.empty()) {
    return false;
  }

  // We currently only support SMS OTP challenge for CardInfoRetrieval.
  for (const CardUnmaskChallengeOption& challenge_option : challenge_options) {
    if (challenge_option.type != CardUnmaskChallengeOptionType::kSmsOtp) {
      return false;
    }
  }

  return true;
}

// Creates the card returned by RetrieveCreditCardForOpaqueToken().
CreditCard CreateCardFromGetDataForAgentResponse(
    const payments::GetDataForAgentResponseDetails& response_details) {
  // FetchCreditCard() can fill a `CreditCard::RecordType::kLocalCard` without
  // an unmasking flow.
  CreditCard card;
  card.set_record_type(CreditCard::RecordType::kLocalCard);
  card.SetNumber(base::UTF8ToUTF16(response_details.card_number));
  card.SetExpirationMonth(response_details.expiration_month);
  card.SetExpirationYear(response_details.expiration_year);
  card.set_cvc(base::UTF8ToUTF16(response_details.cvc));
  return card;
}

void OnDidGetDataForAgent(
    CreditCardAccessManager::OnCreditCardRetrievedForOpaqueTokenCallback
        callback,
    PaymentsRpcResult result,
    const payments::GetDataForAgentResponseDetails& response_details) {
  if (result != PaymentsRpcResult::kSuccess) {
    std::move(callback).Run(std::nullopt);
    return;
  }
  std::move(callback).Run(
      CreateCardFromGetDataForAgentResponse(response_details));
}

}  // namespace

CreditCardAccessManager::CreditCardAccessManager(
    BrowserAutofillManager* manager)
    : manager_(CHECK_DEREF(manager)) {}

CreditCardAccessManager::~CreditCardAccessManager() {
  // This clears the record type of the most recently autofilled card with no
  // interactive authentication flow upon page navigation, as page navigation
  // results in us destroying the current CreditCardAccessManager and creating a
  // new one.
  if (auto* form_data_importer = autofill_client().GetFormDataImporter()) {
    form_data_importer->GetPaymentsFormDataImporter()
        .SetPaymentMethodTypeIfNonInteractiveAuthenticationFlowCompleted(
            std::nullopt);
  }
  // Reset informs observers that pending fetch requests are now considered
  // failed.
  Reset();
  NotifyObservers(&Observer::OnCreditCardAccessManagerDestroyed);
}

void CreditCardAccessManager::AddObserver(Observer* observer) {
  observers_.AddObserver(observer);
}

void CreditCardAccessManager::RemoveObserver(Observer* observer) {
  observers_.RemoveObserver(observer);
}

void CreditCardAccessManager::UpdateCreditCardFormEventLogger() {
  size_t server_record_type_count = 0;
  size_t local_record_type_count = 0;
  for (const CreditCard* credit_card :
       payments_data_manager().GetCreditCards()) {
    if (credit_card->record_type() == CreditCard::RecordType::kLocalCard) {
      local_record_type_count++;
    } else {
      server_record_type_count++;
    }
  }
  form_event_logger().set_server_record_type_count(server_record_type_count);
  form_event_logger().set_local_record_type_count(local_record_type_count);
}

bool CreditCardAccessManager::UnmaskedCardCacheIsEmpty() {
  return unmasked_card_cache_.empty();
}

std::vector<const CachedServerCardInfo*>
CreditCardAccessManager::GetCachedUnmaskedCards() const {
  std::vector<const CachedServerCardInfo*> unmasked_cards;
  for (const auto& [key, card_info] : unmasked_card_cache_) {
    unmasked_cards.push_back(&card_info);
  }
  return unmasked_cards;
}

bool CreditCardAccessManager::IsCardPresentInUnmaskedCache(
    const CreditCard& card) const {
  return unmasked_card_cache_.find(GetKeyForUnmaskedCardsCache(card)) !=
         unmasked_card_cache_.end();
}

bool CreditCardAccessManager::ShouldClearPreviewedForm() {
  return !is_authentication_in_progress_;
}

void CreditCardAccessManager::PrepareToFetchCreditCard() {
#if !BUILDFLAG(IS_IOS)
  // No need to fetch details if there are no server cards.
  if (std::ranges::all_of(GetCreditCardsToSuggest(payments_data_manager()),
                          &CreditCard::IsLocalCard)) {
    return;
  }

  // Do not make a preflight call if unnecessary, such as if one is already in
  // progress or a recently-returned call should be currently used.
  if (!can_fetch_unmask_details_) {
    return;
  }
  // As we may now be making a GetUnmaskDetails call, disallow further calls
  // until the current preflight call has been used or has timed out.
  can_fetch_unmask_details_ = false;

  // Reset in case a late response was ignored.
  ready_to_start_authentication_.Reset();

  GetUnmaskDetails();
#endif
}

void CreditCardAccessManager::GetUnmaskDetails() {
#if !BUILDFLAG(IS_IOS)
  // If there is already an unmask details request in progress, do not initiate
  // another one and return early.
  if (unmask_details_request_in_progress_) {
    return;
  }

  // Log that we are initiating the card unmask preflight flow.
  autofill_metrics::LogCardUnmaskPreflightInitiated();

  unmask_details_request_in_progress_ = true;
  preflight_call_timestamp_ = base::TimeTicks::Now();
  payments_autofill_client().GetPaymentsNetworkInterface()->GetUnmaskDetails(
      base::BindOnce(&CreditCardAccessManager::OnDidGetUnmaskDetails,
                     GetWeakPtr()),
      payments_data_manager().app_locale());
  autofill_metrics::LogCardUnmaskPreflightCalled(/*is_user_opted_in=*/false);
#endif
}

void CreditCardAccessManager::LogMetricsAndFillFormForServerUnmaskFlows(
    UnmaskAuthFlowType unmask_auth_flow_type) {
  ServerCardUnmaskFlowType flow_type = ServerCardUnmaskFlowType::kUnspecified;
  switch (unmask_auth_flow_type) {
    case UnmaskAuthFlowType::kCvcThenFido:
    case UnmaskAuthFlowType::kFido:
      form_event_logger().LogCardUnmaskAuthenticationPromptCompleted(
          unmask_auth_flow_type_);
      if (card_->record_type() == CreditCard::RecordType::kVirtualCard) {
        flow_type = ServerCardUnmaskFlowType::kFidoOnly;
      }
      if (!card_->cvc().empty()) {
        autofill_metrics::LogCvcFilling(
            autofill_metrics::CvcFillingFlowType::kFido, card_->record_type());
      }
      break;
    case UnmaskAuthFlowType::kOtp:
      flow_type = ServerCardUnmaskFlowType::kOtpOnly;
      break;
    case UnmaskAuthFlowType::kOtpFallbackFromFido:
      flow_type = ServerCardUnmaskFlowType::kOtpFallbackFromFido;
      break;
    case UnmaskAuthFlowType::kThreeDomainSecure:
      // TODO(crbug.com/41494927): Add logging for kThreeDomainSecure.
    case UnmaskAuthFlowType::kThreeDomainSecureConsentAlreadyGiven:
      // TODO(crbug.com/41494927): Add logging for
      // kThreeDomainSecureConsentAlreadyGiven.
    case UnmaskAuthFlowType::kCvc:
    case UnmaskAuthFlowType::kCvcFallbackFromFido:
    case UnmaskAuthFlowType::kNone:
      NOTREACHED();
  }
  autofill_metrics::LogServerCardUnmaskResult(
      ServerCardUnmaskResult::kAuthenticationUnmasked,
      card_->record_type() == CreditCard::RecordType::kVirtualCard
          ? PaymentsRpcCardType::kVirtualCard
          : PaymentsRpcCardType::kServerCard,
      flow_type);
  if (card_->IsEnrolledInCardInfoRetrieval() &&
      (unmask_auth_flow_type == UnmaskAuthFlowType::kOtp ||
       unmask_auth_flow_type == UnmaskAuthFlowType::kOtpFallbackFromFido)) {
    autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
        CardInfoRetrievalEnrolledUnmaskResult::kAuthenticationUnmasked);
  }
  OnCreditCardFetched(*card_, /*card_was_fetched_from_cache=*/false);
}

void CreditCardAccessManager::OnDidGetUnmaskDetails(
    PaymentsRpcResult result,
    payments::UnmaskDetails& unmask_details) {
  // Log latency for preflight call.
  if (preflight_call_timestamp_.has_value()) {
    autofill_metrics::LogCardUnmaskPreflightDuration(
        base::TimeTicks::Now() - *preflight_call_timestamp_);
  }

  unmask_details_request_in_progress_ = false;
  unmask_details_ = unmask_details;

  // TODO(crbug.com/40253859): Check that the user is off the record separately.
  unmask_details_.server_denotes_fido_eligible_but_not_opted_in =
      unmask_details_.server_denotes_fido_eligible_but_not_opted_in &&
      !autofill_client().IsOffTheRecord();

  // Set delay as FIDO request timeout if available, otherwise set to default.
  base::TimeDelta delay = kDelayForGetUnmaskDetails;
  if (!unmask_details_.fido_request_options.empty()) {
    if (std::optional<int> request_timeout =
            unmask_details_.fido_request_options.FindInt("timeout_millis")) {
      delay = base::Milliseconds(*request_timeout);
    }
  }

  ready_to_start_authentication_.Signal();

  // Use the weak_ptr here so that the delayed task won't be executed if the
  // |credit_card_access_manager| is reset.
  base::SequencedTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE,
      base::BindOnce(&CreditCardAccessManager::SignalCanFetchUnmaskDetails,
                     GetWeakPtr()),
      delay);
}

void CreditCardAccessManager::FetchCreditCard(
    const CreditCard* card,
    bool require_user_confirmation,
    OnCreditCardFetchedCallback on_credit_card_fetched) {
  // TODO(crbug.com/561395976): Run additional authentication if
  // `require_user_confirmation` and no authentication is triggered for the
  // user.
  auto* form_data_importer = autofill_client().GetFormDataImporter();
  CHECK(form_data_importer);
  form_data_importer->GetPaymentsFormDataImporter()
      .fetched_payments_data_context() =
      payments::PaymentsFormDataImporter::FetchedPaymentsDataContext();
  // Reset the variable in PaymentsFormDataImporter that denotes if
  // non-interactive authentication happened. This variable will be set to a
  // value if a payments autofill non-interactive flow successfully completes.
  form_data_importer->GetPaymentsFormDataImporter()
      .SetPaymentMethodTypeIfNonInteractiveAuthenticationFlowCompleted(
          std::nullopt);

  // Abort if authentication is already in progress, but don't reset status.
  if (is_authentication_in_progress_) {
    return;
  }

  // If card is nullptr we reset all states and abort authentication.
  if (!card) {
    Reset();
    return;
  }

  // Get the card's record type to correctly handle its fetching.
  NotifyObservers(&Observer::OnCreditCardFetchStarted, *card);
  CreditCard::RecordType record_type = card->record_type();
  on_credit_card_fetched_callback_ = std::move(on_credit_card_fetched);

  // Log the server card unmasking attempt, and differentiate based on server
  // card or virtual card.
  if (ShouldLogServerCardUnmaskAttemptMetrics(record_type)) {
    autofill_metrics::LogServerCardUnmaskAttempt(
        record_type == CreditCard::RecordType::kVirtualCard
            ? PaymentsRpcCardType::kVirtualCard
            : PaymentsRpcCardType::kServerCard);
  }

  // If the to-be-unmasked card is a virtual card eligible card, send the
  // virtual card enrollment preflight call early.
  auto* virtual_card_enrollment_manager =
      payments_autofill_client().GetVirtualCardEnrollmentManager();
  bool should_init_virtual_card_enrollment = false;
  if (virtual_card_enrollment_manager) {
    if (base::FeatureList::IsEnabled(
            features::kAutofillFixVcnStrikeDatabaseFallback)) {
      // `card_unmasked_from_cache` is left unset so that the downstream
      // latency timestamp is not recorded here; it is recorded at form import
      // time instead.
      should_init_virtual_card_enrollment =
          virtual_card_enrollment_manager->ShouldOfferVirtualCardEnrollment(
              *card, /*card_instrument_id=*/card->instrument_id(),
              /*card_unmasked_from_cache=*/std::nullopt,
              VirtualCardEnrollmentSource::kDownstream);
    } else {
      should_init_virtual_card_enrollment =
          card->virtual_card_enrollment_state() ==
          CreditCard::VirtualCardEnrollmentState::kUnenrolledAndEligible;
    }
  }
  if (should_init_virtual_card_enrollment) {
    // Set empty callback as we need to wait for form submission & card
    // extraction from the form, before we start the next step.
    virtual_card_enrollment_manager->InitVirtualCardEnroll(
        *card, VirtualCardEnrollmentSource::kDownstream,
        /*virtual_card_enrollment_fields_loaded_callback=*/base::DoNothing());
  }

  // If card has been previously unmasked, use cached data.
  std::unordered_map<std::string, CachedServerCardInfo>::iterator it =
      unmasked_card_cache_.find(GetKeyForUnmaskedCardsCache(*card));
  if (it != unmasked_card_cache_.end()) {  // key is in cache
    it->second.card.set_cvc(it->second.cvc);
    OnCreditCardFetched(it->second.card, /*card_was_fetched_from_cache=*/true);

    autofill_metrics::LogServerCardUnmaskResult(
        ServerCardUnmaskResult::kLocalCacheHit, record_type,
        ServerCardUnmaskFlowType::kUnspecified);

    Reset();
    return;
  }

  card_ = std::make_unique<CreditCard>(*card);
  switch (record_type) {
    case CreditCard::RecordType::kVirtualCard:
      return FetchVirtualCard();
    case CreditCard::RecordType::kMaskedServerCard:
      return FetchMaskedServerCard();
    case CreditCard::RecordType::kLocalCard:
      return FetchLocalCard();
    case CreditCard::RecordType::kFullServerCard:
      // Full server cards are only possible after a previous unmasking on the
      // same page. When that happens, subsequent repeat fills of the unmasked
      // card should flow through the cache and not reach here.
      NOTREACHED();
  }
}

void CreditCardAccessManager::RetrieveCreditCardForOpaqueToken(
    const std::string& credit_card_opaque_token,
    OnCreditCardRetrievedForOpaqueTokenCallback callback) {
  if (base::CommandLine::ForCurrentProcess()->HasSwitch(
          kUseMockOpaqueTokenCardSwitch)) {
    CreditCard dummy_card;
    dummy_card.set_record_type(CreditCard::RecordType::kLocalCard);
    dummy_card.SetRawInfo(CREDIT_CARD_NAME_FULL, u"Elisa Beckett");
    dummy_card.SetRawInfo(CREDIT_CARD_NUMBER, u"4111111111111111");
    dummy_card.SetRawInfo(CREDIT_CARD_EXP_MONTH, u"12");
    dummy_card.SetRawInfo(CREDIT_CARD_EXP_4_DIGIT_YEAR, u"2028");
    dummy_card.SetNickname(u"Elisa's Card");
    dummy_card.set_cvc(u"123");

    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(callback), std::move(dummy_card)));
    return;
  }

  payments::MultipleRequestPaymentsNetworkInterface* network_interface =
      payments_autofill_client().GetMultipleRequestPaymentsNetworkInterface();
  if (credit_card_opaque_token.empty() || !network_interface) {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(std::move(callback), std::nullopt));
    return;
  }

  payments::GetDataForAgentRequestDetails request_details;
  request_details.opaque_token = credit_card_opaque_token;
  request_details.app_locale = payments_data_manager().app_locale();
  // The token is single use, so a failed request is not retried. The response
  // handler does not depend on `this`, so that `callback` is run even if
  // `this` is destroyed while the request is in flight.
  network_interface->GetDataForAgent(
      request_details,
      base::BindOnce(&OnDidGetDataForAgent, std::move(callback)));
}

bool CreditCardAccessManager::IsMaskedServerCardRiskBasedAuthAvailable() const {
  bool is_card_info_retrieval_enrolled =
      (card_->card_info_retrieval_enrollment_state() ==
       CreditCard::CardInfoRetrievalEnrollmentState::kRetrievalEnrolled);
  return !card_->IsExpired(AutofillClock::Now()) &&
         (base::FeatureList::IsEnabled(
              features::kAutofillEnableFpanRiskBasedAuthentication) ||
          is_card_info_retrieval_enrolled);
}

void CreditCardAccessManager::SignalCanFetchUnmaskDetails() {
  can_fetch_unmask_details_ = true;
}

void CreditCardAccessManager::CacheUnmaskedCardInfo(const CreditCard& card,
                                                    const std::u16string& cvc) {
  DCHECK(card.record_type() == CreditCard::RecordType::kFullServerCard ||
         card.record_type() == CreditCard::RecordType::kVirtualCard);
  std::string identifier =
      card.record_type() == CreditCard::RecordType::kVirtualCard
          ? card.server_id() + kVirtualCardIdentifier
          : card.server_id();
  CachedServerCardInfo card_info = {card, cvc, /*cache_uses=*/0};
  unmasked_card_cache_[identifier] = card_info;
}

void CreditCardAccessManager::StartAuthenticationFlow() {
  if (card_->record_type() == CreditCard::RecordType::kVirtualCard) {
    StartAuthenticationFlowForVirtualCard();
  } else {
    StartAuthenticationFlowForMaskedServerCard();
  }
}

void CreditCardAccessManager::StartAuthenticationFlowForVirtualCard() {
  // We first check if other options are provided. If not, end the session and
  // display an error dialog.
  std::vector<CardUnmaskChallengeOption>& challenge_options =
      risk_based_authentication_response_.card_unmask_challenge_options;
  if (challenge_options.empty()) {
    payments_autofill_client().ShowAutofillErrorDialog(
        AutofillErrorDialogContext::WithVirtualCardPermanentOrTemporaryError(
            /*is_permanent_error=*/true));
    Reset();
    autofill_metrics::LogServerCardUnmaskResult(
        ServerCardUnmaskResult::kOnlyFidoAvailableButNotOptedIn,
        PaymentsRpcCardType::kVirtualCard, ServerCardUnmaskFlowType::kFidoOnly);
    return;
  }

  // If we only have one challenge option, and it is a CVC challenge option, go
  // directly to the CVC input dialog.
  if (challenge_options.size() == 1 &&
      challenge_options[0].type == CardUnmaskChallengeOptionType::kCvc) {
    selected_challenge_option_ = &challenge_options[0];
    Authenticate(UnmaskAuthFlowType::kCvc);
    return;
  }

  // If we only have one challenge option, and it is a 3DS challenge option,
  // authenticate as kThreeDomainSecure flow type.
  if (challenge_options.size() == 1 &&
      challenge_options[0].type ==
          CardUnmaskChallengeOptionType::kThreeDomainSecure) {
    selected_challenge_option_ = &challenge_options[0];
    Authenticate(UnmaskAuthFlowType::kThreeDomainSecure);
    return;
  }

  // If we have multiple challenge options available, render the challenge
  // option selection dialog. This dialog also handles the case where we only
  // have an OTP challenge option.
  ShowUnmaskAuthenticatorSelectionDialog();
}

void CreditCardAccessManager::StartAuthenticationFlowForMaskedServerCard() {
  // We check if the card is enrolled in runtime retrieval and only SMS OTP
  // challenge options are present, then render the challenge option selection
  // dialog. Currently the selection dialog box is only supported for SMS OTP
  // challenges for masked server cards.
  if (IsEligibleForCardInfoRetrievalAuthentication(
          *card_,
          risk_based_authentication_response_.card_unmask_challenge_options)) {
    ShowUnmaskAuthenticatorSelectionDialog();
    return;
  }

  // CVC auth is the only interactive authentication available for a masked
  // server card.
  Authenticate(UnmaskAuthFlowType::kCvc);
}

void CreditCardAccessManager::Authenticate(
    UnmaskAuthFlowType unmask_auth_flow_type) {
  unmask_auth_flow_type_ = unmask_auth_flow_type;

  // Reset now that we have started authentication.
  ready_to_start_authentication_.Reset();
  unmask_details_request_in_progress_ = false;

  form_event_logger().LogCardUnmaskAuthenticationPromptShown(
      unmask_auth_flow_type_);

  switch (unmask_auth_flow_type_) {
    // The WebAuthn flows are no longer reachable; keep their enum values so
    // that they fall back to CVC authentication if they are ever set.
    case UnmaskAuthFlowType::kFido:
    case UnmaskAuthFlowType::kCvcThenFido:
    case UnmaskAuthFlowType::kCvc:
    case UnmaskAuthFlowType::kCvcFallbackFromFido: {
      // Delegate the task to CreditCardCvcAuthenticator.
      // If we are in the virtual card CVC auth case, we must also pass in
      // the vcn context token and the selected challenge option.
      if (card_->record_type() == CreditCard::RecordType::kVirtualCard) {
        DCHECK(selected_challenge_option_);
        payments_autofill_client().GetCvcAuthenticator().Authenticate(
            *card_, GetWeakPtr(),
            risk_based_authentication_response_.context_token,
            *selected_challenge_option_);
      } else if (IsMaskedServerCardRiskBasedAuthAvailable() &&
                 (!IsCardOnDeviceVerificationEnforced() ||
                  !risk_based_authentication_response_.context_token.empty())) {
        // Verified card, but yellow-pathed by Risk-based auth.
        CHECK(!risk_based_authentication_response_.context_token.empty());
        payments_autofill_client().GetCvcAuthenticator().Authenticate(
            *card_, GetWeakPtr(),
            risk_based_authentication_response_.context_token);
      } else {
        // Unverified card forcing CVC auth instead of Risk-based auth, or
        // Risk-based auth is unavailable.
        payments_autofill_client().GetCvcAuthenticator().Authenticate(
            *card_, GetWeakPtr());
      }
      break;
    }
    case UnmaskAuthFlowType::kOtp:
    case UnmaskAuthFlowType::kOtpFallbackFromFido: {
      CHECK(card_->record_type() == CreditCard::RecordType::kVirtualCard ||
            card_->record_type() == CreditCard::RecordType::kMaskedServerCard);
      // Delegate the task to CreditCardOtpAuthenticator.
      DCHECK(selected_challenge_option_);
      payments_autofill_client()
          .GetOtpAuthenticator()
          ->OnChallengeOptionSelected(
              *card_, *selected_challenge_option_, GetWeakPtr(),
              risk_based_authentication_response_.context_token,
              payments::GetBillingCustomerId(payments_data_manager()));
      break;
    }
    case UnmaskAuthFlowType::kThreeDomainSecure:
    case UnmaskAuthFlowType::kThreeDomainSecureConsentAlreadyGiven: {
      CHECK(card_);
      CHECK(selected_challenge_option_);
      payments::PaymentsWindowManager::Vcn3dsContext vcn_3ds_context;
      vcn_3ds_context.context_token =
          risk_based_authentication_response_.context_token;
      vcn_3ds_context.card = *card_;
      vcn_3ds_context.challenge_option = *selected_challenge_option_;
      vcn_3ds_context.completion_callback = base::BindOnce(
          &CreditCardAccessManager::OnVcn3dsAuthenticationComplete,
          GetWeakPtr());
      vcn_3ds_context.user_consent_already_given =
          unmask_auth_flow_type_ ==
          UnmaskAuthFlowType::kThreeDomainSecureConsentAlreadyGiven;
      payments_autofill_client()
          .GetPaymentsWindowManager()
          ->InitVcn3dsAuthentication(std::move(vcn_3ds_context));
      break;
    }
    case UnmaskAuthFlowType::kNone:
      NOTREACHED();
  }
}

void CreditCardAccessManager::OnCvcAuthenticationComplete(
    const CreditCardCvcAuthenticator::CvcAuthenticationResponse& response) {
  is_authentication_in_progress_ = false;
  can_fetch_unmask_details_ = true;

  // Save credit card for caching purpose. CVC is also saved if response
  // contains CVC. `response.card` can be nullptr in the case of an error in the
  // response, and the flow ends below.
  if (response.card) {
    // TODO(crbug.com/40929439): Deprecate `response.cvc` and
    // `response.card.cvc`.
    card_ = std::make_unique<CreditCard>(*response.card);
    card_->set_cvc(response.cvc);
  }

  if (response.did_succeed) {
    form_event_logger().LogCardUnmaskAuthenticationPromptCompleted(
        unmask_auth_flow_type_);
    OnCreditCardFetched(*card_, /*card_was_fetched_from_cache=*/false);
    unmask_auth_flow_type_ = UnmaskAuthFlowType::kNone;
  } else {
    Reset();
  }
}

bool CreditCardAccessManager::ShouldOfferFidoAuth() const {
  // There is no WebAuthn support, so card unmasking never offers FIDO opt-in.
  return false;
}

bool CreditCardAccessManager::UserOptedInToFidoFromSettingsPageOnMobile()
    const {
  return false;
}

void CreditCardAccessManager::OnOtpAuthenticationComplete(
    const OtpAuthenticationResponse& response) {
  // Save credit card for caching purpose. CVC is also saved if response
  // contains CVC. `response.card` can be nullptr in the case of an error in the
  // response. If the response has an error, we will safely pass nullptr and
  // that it is an error into the `OnCreditCardFetchedCallback` and end the
  // flow.
  if (response.card) {
    card_ = std::make_unique<CreditCard>(*response.card);
    card_->set_cvc(response.cvc);
  }
  if (response.result == OtpAuthenticationResponse::Result::kSuccess) {
    // Authentication succeeded, log metrics and fill the form.
    LogMetricsAndFillFormForServerUnmaskFlows(unmask_auth_flow_type_);
  } else {
    // Authentication failed, log the proper error metrics.
    ServerCardUnmaskResult server_card_unmask_result =
        ServerCardUnmaskResult::kUnknown;
    CardInfoRetrievalEnrolledUnmaskResult
        card_info_retrieval_enrolled_card_unmask_result =
            CardInfoRetrievalEnrolledUnmaskResult::kUnknown;
    switch (response.result) {
      case OtpAuthenticationResponse::Result::kFlowCancelled:
        server_card_unmask_result = ServerCardUnmaskResult::kFlowCancelled;
        card_info_retrieval_enrolled_card_unmask_result =
            CardInfoRetrievalEnrolledUnmaskResult::kFlowCancelled;
        break;
      case OtpAuthenticationResponse::Result::kGenericError:
        server_card_unmask_result = ServerCardUnmaskResult::kUnexpectedError;
        card_info_retrieval_enrolled_card_unmask_result =
            CardInfoRetrievalEnrolledUnmaskResult::kUnexpectedError;
        break;
      case OtpAuthenticationResponse::Result::kAuthenticationError:
        server_card_unmask_result =
            ServerCardUnmaskResult::kAuthenticationError;
        card_info_retrieval_enrolled_card_unmask_result =
            CardInfoRetrievalEnrolledUnmaskResult::kAuthenticationError;
        break;
      case OtpAuthenticationResponse::Result::kVirtualCardRetrievalError:
        server_card_unmask_result =
            ServerCardUnmaskResult::kVirtualCardRetrievalError;
        break;
      case OtpAuthenticationResponse::Result::kSuccess:
      case OtpAuthenticationResponse::Result::kUnknown:
        NOTREACHED();
    }

    ServerCardUnmaskFlowType flow_type;
    if (unmask_auth_flow_type_ == UnmaskAuthFlowType::kOtp) {
      flow_type = ServerCardUnmaskFlowType::kOtpOnly;
    } else {
      DCHECK(unmask_auth_flow_type_ ==
             UnmaskAuthFlowType::kOtpFallbackFromFido);
      flow_type = ServerCardUnmaskFlowType::kOtpFallbackFromFido;
    }
    autofill_metrics::LogServerCardUnmaskResult(
        server_card_unmask_result, PaymentsRpcCardType::kVirtualCard,
        flow_type);
    if (card_->IsEnrolledInCardInfoRetrieval()) {
      autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
          card_info_retrieval_enrolled_card_unmask_result);
    }
  }

  Reset();
}

std::string CreditCardAccessManager::GetKeyForUnmaskedCardsCache(
    const CreditCard& card) const {
  std::string key = card.server_id();
  if (card.record_type() == CreditCard::RecordType::kVirtualCard) {
    key += kVirtualCardIdentifier;
  }
  return key;
}

bool CreditCardAccessManager::ShouldWaitForPreflightCallResponse(
    bool get_unmask_details_returned,
    bool risk_based_auth_available) {
  // The response is already available, so there is nothing to wait for.
  if (get_unmask_details_returned) {
    return false;
  }

  if (!risk_based_auth_available) {
    return false;
  }

  // The risk-based authentication only blocks on the unmask details once
  // card-on-device verification is enforced; before that it starts
  // authenticating immediately and does not need to wait.
  if (!IsCardOnDeviceVerificationEnforced()) {
    return false;
  }

  // Card-on-device verification requires the unmask details before any
  // authentication starts, and a response can only arrive if a preflight call
  // was issued. Otherwise waiting could only ever end in a timeout.
  return unmask_details_request_in_progress_;
}

std::optional<autofill_metrics::CardVerificationStatus>
CreditCardAccessManager::GetCardVerificationStatus(
    bool get_unmask_details_returned) const {
  if (!IsCardOnDeviceVerificationEnforced()) {
    return std::nullopt;
  }

  if (!get_unmask_details_returned) {
    return autofill_metrics::CardVerificationStatus::kTimedOut;
  }
  return unmask_details_.verified_instrument_ids.contains(
             card_->instrument_id())
             ? autofill_metrics::CardVerificationStatus::kVerified
             : autofill_metrics::CardVerificationStatus::kUnverified;
}

bool CreditCardAccessManager::ShouldForceCvcAuthentication(
    bool get_unmask_details_returned) const {
  std::optional<autofill_metrics::CardVerificationStatus> status =
      GetCardVerificationStatus(get_unmask_details_returned);
  return status.has_value() &&
         status.value() != autofill_metrics::CardVerificationStatus::kVerified;
}

void CreditCardAccessManager::FetchMaskedServerCard() {
  is_authentication_in_progress_ = true;

  bool get_unmask_details_returned =
      ready_to_start_authentication_.IsSignaled();
  const bool risk_based_auth_available =
      IsMaskedServerCardRiskBasedAuthAvailable();

  const bool should_wait_for_preflight = ShouldWaitForPreflightCallResponse(
      get_unmask_details_returned, risk_based_auth_available);

  // These metrics describe the state of the preflight call at the time the card
  // was chosen, so they are logged before the wait rather than after it.
#if !BUILDFLAG(IS_IOS)
  {
    const autofill_metrics::PreflightCallEvent preflight_call_event =
        get_unmask_details_returned
            ? autofill_metrics::PreflightCallEvent::
                  kPreflightCallReturnedBeforeCardChosen
            : autofill_metrics::PreflightCallEvent::
                  kCardChosenBeforePreflightCallReturned;
    const bool is_user_opted_in = false;

    if (risk_based_auth_available) {
      autofill_metrics::LogPreflightCallResponseReceivedOnCardSelection(
          preflight_call_event, is_user_opted_in,
          CreditCard::RecordType::kMaskedServerCard);
    }

    // `UserPerceivedLatencyOnCardSelection` records whether the user had to
    // wait for the preflight call response after choosing a card. It has to be
    // logged whenever the flow can block on that response, so that it stays
    // paired with the `.Duration` and timeout histograms
    // (`.TimedOutCvcFallback` for legacy flows, `.RiskBased.TimedOut` for the
    // risk-based flow) that OnStopWaitingForUnmaskDetails() emits. The
    // risk-based flow only blocks once card-on-device verification is enforced;
    // before that it starts authenticating immediately.
    if (!risk_based_auth_available || IsCardOnDeviceVerificationEnforced()) {
      autofill_metrics::LogUserPerceivedLatencyOnCardSelection(
          preflight_call_event, is_user_opted_in);
    }
  }
#endif

  if (risk_based_auth_available) {
    // The progress dialog covers both the wait for the preflight call response
    // and any risk-based authentication that might follow it. If the preflight
    // call is still running, we should show the progress dialog since we need
    // to know if the card is verified or unverified first. If the preflight
    // call has returned and we've determined it's an unverified card and are
    // forcing CVC auth, we should *not* show the progress dialog since we will
    // proceed immediately to CVC auth.
    waiting_for_preflight_call_response_ = should_wait_for_preflight;
    if (should_wait_for_preflight ||
        !ShouldForceCvcAuthentication(get_unmask_details_returned)) {
      payments_autofill_client().ShowAutofillProgressDialog(
          card_->card_info_retrieval_enrollment_state() ==
                  CreditCard::CardInfoRetrievalEnrollmentState::
                      kRetrievalEnrolled
              ? AutofillProgressUiType::
                    kCardInfoRetrievalEnrolledUnmaskProgressUi
              : AutofillProgressUiType::kServerCardUnmaskProgressUi,
          /*cancel_callback=*/
          should_wait_for_preflight
              ? base::BindOnce(
                    &CreditCardAccessManager::OnMaskedServerCardUnmaskCancelled,
                    GetWeakPtr())
              : base::BindOnce(
                    &CreditCardRiskBasedAuthenticator::OnUnmaskCancelled,
                    payments_autofill_client()
                        .GetRiskBasedAuthenticator()
                        ->AsWeakPtr()));
    }
  }

  if (should_wait_for_preflight) {
    card_selected_without_unmask_details_timestamp_ = base::TimeTicks::Now();

    // Wait for `ready_to_start_authentication_` to be signaled by
    // OnDidGetUnmaskDetails() or until timeout before calling
    // OnStopWaitingForUnmaskDetails().
    ready_to_start_authentication_.OnEventOrTimeOut(
        base::BindOnce(&CreditCardAccessManager::OnStopWaitingForUnmaskDetails,
                       GetWeakPtr()),
        kUnmaskDetailsResponseTimeout);
    return;
  }

  AuthenticateForMaskedServerCard(get_unmask_details_returned);
}

void CreditCardAccessManager::AuthenticateForMaskedServerCard(
    bool get_unmask_details_returned) {
  const bool waited_for_preflight =
      std::exchange(waiting_for_preflight_call_response_, false);

  if (IsMaskedServerCardRiskBasedAuthAvailable()) {
    if (std::optional<autofill_metrics::CardVerificationStatus> status =
            GetCardVerificationStatus(get_unmask_details_returned)) {
      autofill_metrics::LogServerControlledReauthCardVerificationStatus(
          status.value());
    }
    if (ShouldForceCvcAuthentication(get_unmask_details_returned)) {
      if (waited_for_preflight) {
        payments_autofill_client().CloseAutofillProgressDialog(
            /*show_confirmation_before_closing=*/false,
            /*no_interactive_authentication_callback=*/base::OnceClosure());
      }
      Authenticate(UnmaskAuthFlowType::kCvc);
      return;
    }

    // Risk-based authentication is handled in CreditCardRiskBasedAuthenticator.
    // Further delegation will be handled in
    // CreditCardAccessManager::OnRiskBasedAuthenticationResponseReceived.
    payments_autofill_client().GetRiskBasedAuthenticator()->Authenticate(
        *card_, GetWeakPtr());
    return;
  }

  StartAuthenticationFlow();
}

void CreditCardAccessManager::FetchVirtualCard() {
  is_authentication_in_progress_ = true;
  payments_autofill_client().ShowAutofillProgressDialog(
      AutofillProgressUiType::kVirtualCardUnmaskProgressUi,
      base::BindOnce(&CreditCardAccessManager::OnVirtualCardUnmaskCancelled,
                     GetWeakPtr()));
  payments_autofill_client().GetRiskBasedAuthenticator()->Authenticate(
      *card_, GetWeakPtr());
}

void CreditCardAccessManager::FetchLocalCard() {
  CHECK_EQ(card_->record_type(), CreditCard::RecordType::kLocalCard);

#if !BUILDFLAG(IS_IOS)
  autofill_metrics::LogUserPerceivedLatencyOnCardSelection(
      autofill_metrics::PreflightCallEvent::kDidNotChooseMaskedCard,
      /*is_user_opted_in=*/false);
#endif

  // Check if we need to authenticate the user before filling the local card.
  if (auto* mandatory_reauth_manager =
          autofill_client()
              .GetPaymentsAutofillClient()
              ->GetOrCreatePaymentsMandatoryReauthManager();
      mandatory_reauth_manager && autofill_client()
                                      .GetPaymentsAutofillClient()
                                      ->IsMandatoryReauthEnabled()) {
    // `StartDeviceAuthenticationForFilling()` will asynchronously trigger
    // the re-authentication flow, so we should avoid calling `Reset()`
    // until the re-authentication flow is complete.
    StartDeviceAuthenticationForFilling(card_.get());
  } else {
    if (!card_->cvc().empty()) {
      autofill_metrics::LogCvcFilling(
          autofill_metrics::CvcFillingFlowType::kNoInteractiveAuthentication,
          CreditCard::RecordType::kLocalCard);
    }
    // Fill immediately if local card, as we do not need to authenticate the
    // user.
    OnCreditCardFetched(*card_, /*card_was_fetched_from_cache=*/false);

    // This local card autofill flow did not have any interactive
    // authentication, so notify the PaymentsFormDataImporter of this.
    autofill_client()
        .GetFormDataImporter()
        ->GetPaymentsFormDataImporter()
        .SetPaymentMethodTypeIfNonInteractiveAuthenticationFlowCompleted(
            payments::MandatoryReauthManager::
                GetNonInteractivePaymentMethodType(
                    CreditCard::RecordType::kLocalCard));

    // `OnCreditCardFetchedCallback` makes a copy of `card` and `cvc` before it
    // asynchronously fills them into the form. Thus we can safely call
    // `Reset()` here, and we should as from this class' point of view the
    // authentication flow is complete.
    Reset();
  }
}

void CreditCardAccessManager::OnRiskBasedAuthenticationResponseReceived(
    const CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse&
        response) {
  selected_challenge_option_ = nullptr;
  switch (response.result) {
    case Result::kNoAuthenticationRequired:
      // If the response indicates no further authentication is required, then
      // complete card information has been fetched from the server (this is
      // ensured in CreditCardRiskBasedAuthenticator).
      CHECK(response.card.has_value());
      card_ = std::make_unique<CreditCard>(response.card.value());
      // When the card being retrieved is a masked server card, the
      // `record_type` was set to kFullServerCard in the
      // CreditCardRiskBasedAuthenticator due to the fact that masked server
      // cards are treated as full server cards after unmasking. Hence we need
      // to explicitly set `record type` to kMaskedServerCard for non virtual
      // cards.
      OnNonInteractiveAuthenticationSuccess(
          response.card->record_type() == CreditCard::RecordType::kVirtualCard
              ? CreditCard::RecordType::kVirtualCard
              : CreditCard::RecordType::kMaskedServerCard);
      break;
    case Result::kAuthenticationRequired:
      // Authenticates users to unmask the card if the response indicates
      // further authentication is required.
      payments_autofill_client().CloseAutofillProgressDialog(
          /*show_confirmation_before_closing=*/false,
          /*no_interactive_authentication_callback=*/base::OnceClosure());
      CHECK(!response.context_token.empty());
      risk_based_authentication_response_ = response;
      StartAuthenticationFlow();
      break;
    case Result::kAuthenticationCancelled:
      autofill_metrics::LogServerCardUnmaskResult(
          ServerCardUnmaskResult::kFlowCancelled, card_->record_type(),
          ServerCardUnmaskFlowType::kRiskBased);
      if (card_->IsEnrolledInCardInfoRetrieval()) {
        autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
            CardInfoRetrievalEnrolledUnmaskResult::kFlowCancelled);
      }
      Reset();
      break;
    case Result::kError:
      // Shows error dialog to users if the authentication failed.
      payments_autofill_client().CloseAutofillProgressDialog(
          /*show_confirmation_before_closing=*/false,
          /*no_interactive_authentication_callback=*/base::OnceClosure());
      payments_autofill_client().ShowAutofillErrorDialog(
          response.error_dialog_context);
      autofill_metrics::LogServerCardUnmaskResult(
          ServerCardUnmaskResult::kAuthenticationError,
          card_->record_type() == CreditCard::RecordType::kVirtualCard
              ? PaymentsRpcCardType::kVirtualCard
              : PaymentsRpcCardType::kServerCard,
          ServerCardUnmaskFlowType::kRiskBased);
      if (card_->IsEnrolledInCardInfoRetrieval()) {
        autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
            CardInfoRetrievalEnrolledUnmaskResult::kAuthenticationError);
      }
      Reset();
      break;
    case Result::kVirtualCardRetrievalError:
      // Shows error dialog to users if the authentication failed.
      payments_autofill_client().CloseAutofillProgressDialog(
          /*show_confirmation_before_closing=*/false,
          /*no_interactive_authentication_callback=*/base::OnceClosure());
      payments_autofill_client().ShowAutofillErrorDialog(
          response.error_dialog_context);
      autofill_metrics::LogServerCardUnmaskResult(
          ServerCardUnmaskResult::kVirtualCardRetrievalError,
          PaymentsRpcCardType::kVirtualCard,
          ServerCardUnmaskFlowType::kRiskBased);
      Reset();
      break;
    case Result::kUnknown:
      NOTREACHED();
  }
}

void CreditCardAccessManager::OnNonInteractiveAuthenticationSuccess(
    CreditCard::RecordType record_type) {
  if (auto* mandatory_reauth_manager =
          autofill_client()
              .GetPaymentsAutofillClient()
              ->GetOrCreatePaymentsMandatoryReauthManager();
      mandatory_reauth_manager && autofill_client()
                                      .GetPaymentsAutofillClient()
                                      ->IsMandatoryReauthEnabled()) {
    // On some operating systems (for example, macOS and Windows), the
    // device authentication prompt freezes Chrome. Thus we can only trigger
    // the prompt after the progress dialog has been closed, which we can do
    // by using the `no_interactive_authentication_callback` parameter in
    // `PaymentsAutofillClient::CloseAutofillProgressDialog()`.
    payments_autofill_client().CloseAutofillProgressDialog(
        /*show_confirmation_before_closing=*/false,
        /*no_interactive_authentication_callback=*/base::BindOnce(
            // `StartDeviceAuthenticationForFilling()` will asynchronously
            // trigger the re-authentication flow, so we should avoid
            // calling `Reset()` until the re-authentication flow is
            // complete.
            &CreditCardAccessManager::StartDeviceAuthenticationForFilling,
            GetWeakPtr(), card_.get()));
  } else {
    payments_autofill_client().CloseAutofillProgressDialog(
        /*show_confirmation_before_closing=*/true,
        /*no_interactive_authentication_callback=*/base::OnceClosure());
    OnCreditCardFetched(*card_, /*card_was_fetched_from_cache=*/false);

    // If the server returned a successful response along with the card's
    // real PAN without requiring interactive authentication, set the
    // `card_record_type_if_non_interactive_authentication_flow_completed_`
    // field in PaymentsFormDataImporter so that MandatoryReauthManager can
    // decide whether to offer mandatory re-auth opt-in for this user.
    autofill_client()
        .GetFormDataImporter()
        ->GetPaymentsFormDataImporter()
        .SetPaymentMethodTypeIfNonInteractiveAuthenticationFlowCompleted(
            payments::MandatoryReauthManager::
                GetNonInteractivePaymentMethodType(record_type));

    autofill_metrics::LogServerCardUnmaskResult(
        ServerCardUnmaskResult::kRiskBasedUnmasked,
        record_type == CreditCard::RecordType::kVirtualCard
            ? PaymentsRpcCardType::kVirtualCard
            : PaymentsRpcCardType::kServerCard,
        ServerCardUnmaskFlowType::kRiskBased);

    if (card_->card_info_retrieval_enrollment_state() ==
        CreditCard::CardInfoRetrievalEnrollmentState::kRetrievalEnrolled) {
      autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
          CardInfoRetrievalEnrolledUnmaskResult::kRiskBasedUnmasked);
    }

    if (!card_->cvc().empty()) {
      autofill_metrics::LogCvcFilling(
          autofill_metrics::CvcFillingFlowType::kNoInteractiveAuthentication,
          record_type);
    }

    // `OnCreditCardFetchedCallback` makes a copy of `card` and `cvc` before it
    // asynchronously fills them into the form. Thus we can safely call
    // `Reset()` here, and we should as from this class' point of view the
    // authentication flow is complete.
    Reset();
  }
}

void CreditCardAccessManager::OnStopWaitingForUnmaskDetails(
    bool get_unmask_details_returned) {
  // If the user had to wait for Unmask Details, log the latency.
  if (card_selected_without_unmask_details_timestamp_.has_value()) {
    autofill_metrics::LogUserPerceivedLatencyOnCardSelectionDuration(
        base::TimeTicks::Now() -
        card_selected_without_unmask_details_timestamp_.value());
    // On a timeout, the risk-based authentication starts without the unmask
    // details, while the other flows fall back to CVC authentication.
    if (IsMaskedServerCardRiskBasedAuthAvailable()) {
      autofill_metrics::LogUserPerceivedLatencyOnCardSelectionRiskBasedTimedOut(
          /*did_time_out=*/!get_unmask_details_returned);
    } else {
      autofill_metrics::
          LogUserPerceivedLatencyOnCardSelectionTimedOutCvcFallback(
              /*did_time_out=*/!get_unmask_details_returned);
    }
    card_selected_without_unmask_details_timestamp_ = std::nullopt;
  }

  // Start the authentication after the wait ends.
  AuthenticateForMaskedServerCard(get_unmask_details_returned);
}

void CreditCardAccessManager::OnMaskedServerCardUnmaskCancelled() {
  if (!waiting_for_preflight_call_response_) {
    // The risk-based authenticator has already taken over the flow, so let it
    // handle the cancellation. It notifies `this` back through
    // OnRiskBasedAuthenticationResponseReceived(), which will log metrics and
    // reset state.
    payments_autofill_client().GetRiskBasedAuthenticator()->OnUnmaskCancelled();
    return;
  }

  // The user cancelled while waiting for the preflight call response, before
  // the risk-based authenticator was involved, so tear the flow down here.
  // `Reset()` invalidates weak pointers and resets
  // `ready_to_start_authentication_`, so the pending
  // OnStopWaitingForUnmaskDetails() callback will not run.
  waiting_for_preflight_call_response_ = false;
  autofill_metrics::LogServerCardUnmaskResult(
      ServerCardUnmaskResult::kFlowCancelled, card_->record_type(),
      ServerCardUnmaskFlowType::kRiskBased);
  if (card_->IsEnrolledInCardInfoRetrieval()) {
    autofill_metrics::LogCardInfoRetrievalEnrolledUnmaskResult(
        CardInfoRetrievalEnrolledUnmaskResult::kFlowCancelled);
  }
  Reset();
}

void CreditCardAccessManager::OnUserAcceptedAuthenticationSelectionDialog(
    const std::string& selected_challenge_option_id) {
  selected_challenge_option_ =
      GetCardUnmaskChallengeOptionForChallengeId(selected_challenge_option_id);

  // This if-statement should never be entered. We will only be selecting
  // challenge options that we passed into the controller from
  // `risk_based_authentication_response_.card_unmask_challenge_options`,
  // which is also the vector that we search for challenge options in. For the
  // context token, the server is guaranteed to always return a VCN context
  // token for the virtual card authentication flow. This if-statement is just
  // here as a safety.
  if (!selected_challenge_option_ ||
      risk_based_authentication_response_.context_token.empty()) {
    NOTREACHED();
  }

  UnmaskAuthFlowType selected_authentication_type = UnmaskAuthFlowType::kNone;
  switch (selected_challenge_option_->type) {
    case CardUnmaskChallengeOptionType::kCvc:
      selected_authentication_type = UnmaskAuthFlowType::kCvc;
      break;
    case CardUnmaskChallengeOptionType::kSmsOtp:
    case CardUnmaskChallengeOptionType::kEmailOtp:
      selected_authentication_type = UnmaskAuthFlowType::kOtp;
      break;
    case CardUnmaskChallengeOptionType::kThreeDomainSecure:
      selected_authentication_type =
          UnmaskAuthFlowType::kThreeDomainSecureConsentAlreadyGiven;
      break;
    case CardUnmaskChallengeOptionType::kUnknownType:
      NOTREACHED();
  }
  Authenticate(selected_authentication_type);
}

void CreditCardAccessManager::OnVirtualCardUnmaskCancelled() {
  if (unmask_auth_flow_type_ == UnmaskAuthFlowType::kOtp ||
      unmask_auth_flow_type_ == UnmaskAuthFlowType::kOtpFallbackFromFido) {
    // It is possible to have the user hit the cancel button during an in-flight
    // Virtual Card Unmask request, so we need to reset the state of the
    // CreditCardOtpAuthenticator as well to ensure the flow does not continue,
    // as continuing the flow can cause a crash.
    payments_autofill_client().GetOtpAuthenticator()->Reset();
  }

  ServerCardUnmaskFlowType flow_type;
  switch (unmask_auth_flow_type_) {
    case UnmaskAuthFlowType::kOtp:
      flow_type = ServerCardUnmaskFlowType::kOtpOnly;
      break;
    case UnmaskAuthFlowType::kOtpFallbackFromFido:
      flow_type = ServerCardUnmaskFlowType::kOtpFallbackFromFido;
      break;
    case UnmaskAuthFlowType::kNone:
      flow_type = ServerCardUnmaskFlowType::kRiskBased;
      break;
    case UnmaskAuthFlowType::kFido:
    case UnmaskAuthFlowType::kCvcThenFido:
    case UnmaskAuthFlowType::kCvcFallbackFromFido:
      DUMP_WILL_BE_NOTREACHED();
      [[fallthrough]];
    case UnmaskAuthFlowType::kThreeDomainSecure:
      // TODO(crbug.com/40240970): Add a flow type for the kThreeDomainSecure
      // flow for metrics.
    case UnmaskAuthFlowType::kThreeDomainSecureConsentAlreadyGiven:
      // TODO(crbug.com/40240970): Add a flow type for the
      // kThreeDomainSecureConsentAlreadyGiven flow for metrics.
    case UnmaskAuthFlowType::kCvc:
      // TODO(crbug.com/40240970): Add a flow type for the CVC flow for metrics.
      Reset();
      return;
  }
  autofill_metrics::LogServerCardUnmaskResult(
      ServerCardUnmaskResult::kFlowCancelled, PaymentsRpcCardType::kVirtualCard,
      flow_type);
  Reset();
}

void CreditCardAccessManager::Reset() {
  weak_ptr_factory_.InvalidateWeakPtrs();
  unmask_auth_flow_type_ = UnmaskAuthFlowType::kNone;
  is_authentication_in_progress_ = false;
  preflight_call_timestamp_ = std::nullopt;
  card_selected_without_unmask_details_timestamp_ = std::nullopt;
  unmask_details_ = payments::UnmaskDetails();
  selected_challenge_option_ = nullptr;
  risk_based_authentication_response_ = {};
  ready_to_start_authentication_.Reset();
  can_fetch_unmask_details_ = true;
  unmask_details_request_in_progress_ = false;
  waiting_for_preflight_call_response_ = false;

  // If the success callback was never called, then there must have been an
  // error.
  if (std::exchange(on_credit_card_fetched_callback_, {})) {
    NotifyObservers(&Observer::OnCreditCardFetchFailed, card_.get());
  }
  card_.reset();
}

void CreditCardAccessManager::ShowUnmaskAuthenticatorSelectionDialog() {
  payments_autofill_client().ShowUnmaskAuthenticatorSelectionDialog(
      risk_based_authentication_response_.card_unmask_challenge_options,
      base::BindOnce(
          &CreditCardAccessManager::OnUserAcceptedAuthenticationSelectionDialog,
          GetWeakPtr()),
      base::BindOnce(&CreditCardAccessManager::OnVirtualCardUnmaskCancelled,
                     GetWeakPtr()));
}

CardUnmaskChallengeOption*
CreditCardAccessManager::GetCardUnmaskChallengeOptionForChallengeId(
    const std::string& challenge_id) {
  CreditCard::RecordType card_record_type = card_->record_type();
  CHECK(card_record_type == CreditCard::RecordType::kVirtualCard ||
        card_record_type == CreditCard::RecordType::kMaskedServerCard);
  std::vector<CardUnmaskChallengeOption>& challenge_options =
      risk_based_authentication_response_.card_unmask_challenge_options;
  return base::LinearFind(
      challenge_options,
      CardUnmaskChallengeOption::ChallengeOptionId(challenge_id),
      &CardUnmaskChallengeOption::id);
}

bool CreditCardAccessManager::ShouldLogServerCardUnmaskAttemptMetrics(
    CreditCard::RecordType record_type) {
  // Full server cards exist only in a temporarily cached state and should never
  // be attempted to be unmasked.
  CHECK_NE(record_type, CreditCard::RecordType::kFullServerCard);

  return record_type == CreditCard::RecordType::kMaskedServerCard ||
         record_type == CreditCard::RecordType::kVirtualCard;
}

void CreditCardAccessManager::StartDeviceAuthenticationForFilling(
    const CreditCard* card) {
  is_authentication_in_progress_ = true;

  payments::MandatoryReauthManager* mandatory_reauth_manager =
      autofill_client()
          .GetPaymentsAutofillClient()
          ->GetOrCreatePaymentsMandatoryReauthManager();
  payments::MandatoryReauthAuthenticationMethod authentication_method =
      mandatory_reauth_manager->GetAuthenticationMethod();

  // If there is no supported auth method on the device, we should skip re-auth
  // and fill the form. Otherwise the user removing authentication on the
  // device will prevent them from using payments autofill. In the settings
  // page, we signal to the user through various means that they need to turn
  // the device's authentication on in order to use re-auth.
  if (!mandatory_reauth_manager->IsDeviceAuthenticationSupported()) {
    LogMandatoryReauthCheckoutFlowUsageEvent(
        payments::MandatoryReauthManager::GetNonInteractivePaymentMethodType(
            card->record_type()),
        authentication_method,
        autofill_metrics::MandatoryReauthAuthenticationFlowEvent::kFlowSkipped);
    OnCreditCardFetched(*card, /*card_was_fetched_from_cache=*/false);
    // `is_authentication_in_progress_` was set above and would otherwise stay
    // true, causing `FetchCreditCard()` to early-return on every subsequent
    // fetch. Mirrors the reset in `OnDeviceAuthenticationResponseForFilling()`.
    // `card` must not be used after this point, as it may point to `card_`.
    Reset();
    return;
  }

  LogMandatoryReauthCheckoutFlowUsageEvent(
      payments::MandatoryReauthManager::GetNonInteractivePaymentMethodType(
          card->record_type()),
      authentication_method,
      autofill_metrics::MandatoryReauthAuthenticationFlowEvent::kFlowStarted);
#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_WIN) || BUILDFLAG(IS_IOS) || \
    BUILDFLAG(IS_CHROMEOS)
  autofill_client()
      .GetPaymentsAutofillClient()
      ->GetOrCreatePaymentsMandatoryReauthManager()
      ->AuthenticateWithMessage(
          l10n_util::GetStringUTF16(
              IDS_PAYMENTS_AUTOFILL_FILLING_MANDATORY_REAUTH),
          base::BindOnce(&CreditCardAccessManager::
                             OnDeviceAuthenticationResponseForFilling,
                         GetWeakPtr(), authentication_method, card));
#elif BUILDFLAG(IS_ANDROID)
  // TODO(crbug.com/40261690): Convert this to
  // MandatoryReauthManager::AuthenticateWithMessage() with the correct message
  // once it is supported. Currently, the message is "Verify it's you".
  autofill_client()
      .GetPaymentsAutofillClient()
      ->GetOrCreatePaymentsMandatoryReauthManager()
      ->Authenticate(base::BindOnce(
          &CreditCardAccessManager::OnDeviceAuthenticationResponseForFilling,
          GetWeakPtr(), authentication_method, card));
#else
  NOTREACHED();
#endif
}

void CreditCardAccessManager::OnDeviceAuthenticationResponseForFilling(
    payments::MandatoryReauthAuthenticationMethod authentication_method,
    const CreditCard* card,
    bool successful_auth) {
  CHECK(card);
  CreditCard::RecordType record_type = card->record_type();

  LogMandatoryReauthCheckoutFlowUsageEvent(
      payments::MandatoryReauthManager::GetNonInteractivePaymentMethodType(
          record_type),
      authentication_method,
      successful_auth
          ? autofill_metrics::MandatoryReauthAuthenticationFlowEvent::
                kFlowSucceeded
          : autofill_metrics::MandatoryReauthAuthenticationFlowEvent::
                kFlowFailed);
  if (successful_auth && !card->cvc().empty()) {
    autofill_metrics::LogCvcFilling(
        autofill_metrics::CvcFillingFlowType::kMandatoryReauth, record_type);
  }
  autofill_metrics::LogServerCardUnmaskResult(
      successful_auth ? ServerCardUnmaskResult::kAuthenticationUnmasked
                      : ServerCardUnmaskResult::kAuthenticationError,
      record_type, ServerCardUnmaskFlowType::kDeviceUnlock);

  if (successful_auth) {
    OnCreditCardFetched(*card, /*card_was_fetched_from_cache=*/false);
  }
  // `on_credit_card_fetched_callback_` makes a copy of `card` and `cvc` before
  // it asynchronously fills them into the form. Thus we can safely call
  // `Reset()` here, and we should as from this class' point of view the
  // authentication flow is complete.
  Reset();
}

void CreditCardAccessManager::OnVcn3dsAuthenticationComplete(
    payments::PaymentsWindowManager::Vcn3dsAuthenticationResponse response) {
  if (response.result ==
      payments::PaymentsWindowManager::Vcn3dsAuthenticationResult::kSuccess) {
    CHECK(response.card.has_value());
    OnCreditCardFetched(response.card.value(),
                        /*card_was_fetched_from_cache=*/false);
    autofill_metrics::LogServerCardUnmaskResult(
        ServerCardUnmaskResult::kAuthenticationUnmasked,
        PaymentsRpcCardType::kVirtualCard,
        ServerCardUnmaskFlowType::kThreeDomainSecure);
    form_event_logger().LogCardUnmaskAuthenticationPromptCompleted(
        unmask_auth_flow_type_);
  } else {
    autofill_metrics::LogServerCardUnmaskResult(
        response.result == payments::PaymentsWindowManager::
                               Vcn3dsAuthenticationResult::kAuthenticationFailed
            ? ServerCardUnmaskResult::kVirtualCardRetrievalError
            : ServerCardUnmaskResult::kFlowCancelled,
        PaymentsRpcCardType::kVirtualCard,
        ServerCardUnmaskFlowType::kThreeDomainSecure);
  }
  Reset();
}

void CreditCardAccessManager::OnCreditCardFetched(
    const CreditCard& card,
    bool card_was_fetched_from_cache) {
  auto* form_data_importer = autofill_client().GetFormDataImporter();
  CHECK(form_data_importer);
  auto& context = form_data_importer->GetPaymentsFormDataImporter()
                      .fetched_payments_data_context();
  context.fetched_card_instrument_id = card.instrument_id();
  context.card_was_fetched_from_cache = card_was_fetched_from_cache;
  if (on_credit_card_fetched_callback_) {
    std::move(on_credit_card_fetched_callback_).Run(card);
  }
  NotifyObservers(&Observer::OnCreditCardFetchSucceeded, card);
}

}  // namespace autofill
