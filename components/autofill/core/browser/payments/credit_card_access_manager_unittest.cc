// Copyright 2019 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "components/autofill/core/browser/payments/credit_card_access_manager.h"

#include <stddef.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/base64.h"
#include "base/functional/bind.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/utf_string_conversions.h"
#include "base/test/metrics/histogram_tester.h"
#include "base/test/scoped_feature_list.h"
#include "base/test/test_future.h"
#include "base/values.h"
#include "build/build_config.h"
#include "components/autofill/core/browser/data_manager/payments/payments_data_manager.h"
#include "components/autofill/core/browser/data_manager/test_personal_data_manager.h"
#include "components/autofill/core/browser/data_model/payments/credit_card.h"
#include "components/autofill/core/browser/form_import/form_data_importer_test_api.h"
#include "components/autofill/core/browser/form_import/payments/payments_form_data_importer.h"
#include "components/autofill/core/browser/form_import/payments/payments_form_data_importer_test_api.h"
#include "components/autofill/core/browser/foundations/test_autofill_client.h"
#include "components/autofill/core/browser/foundations/test_autofill_driver.h"
#include "components/autofill/core/browser/metrics/form_events/credit_card_form_event_logger.h"
#include "components/autofill/core/browser/metrics/form_events/credit_card_form_event_logger_test_api.h"
#include "components/autofill/core/browser/metrics/payments/better_auth_metrics.h"
#include "components/autofill/core/browser/metrics/payments/card_unmask_authentication_metrics.h"
#include "components/autofill/core/browser/metrics/payments/card_unmask_flow_metrics.h"
#include "components/autofill/core/browser/payments/autofill_error_dialog_context.h"
#include "components/autofill/core/browser/payments/card_unmask_challenge_option.h"
#include "components/autofill/core/browser/payments/credit_card_access_manager_test_api.h"
#include "components/autofill/core/browser/payments/credit_card_access_manager_test_base.h"
#include "components/autofill/core/browser/payments/credit_card_cvc_authenticator.h"
#include "components/autofill/core/browser/payments/credit_card_risk_based_authenticator.h"
#include "components/autofill/core/browser/payments/mock_credit_card_access_manager_observer.h"
#include "components/autofill/core/browser/payments/payments_autofill_client.h"
#include "components/autofill/core/browser/payments/payments_window_manager.h"
#include "components/autofill/core/browser/payments/test/mock_multiple_request_payments_network_interface.h"
#include "components/autofill/core/browser/payments/test/mock_payments_window_manager.h"
#include "components/autofill/core/browser/payments/test/mock_virtual_card_enrollment_manager.h"
#include "components/autofill/core/browser/payments/test/test_credit_card_otp_authenticator.h"
#include "components/autofill/core/browser/payments/virtual_card_enrollment_manager_test_api.h"
#include "components/autofill/core/browser/strike_databases/payments/virtual_card_enrollment_strike_database.h"
#include "components/autofill/core/browser/test_utils/autofill_test_util.h"
#include "components/autofill/core/browser/ui/payments/autofill_progress_ui_type.h"
#include "components/autofill/core/common/autofill_payments_features.h"
#include "components/autofill/core/common/autofill_prefs.h"
#include "testing/gtest/include/gtest/gtest.h"

#if BUILDFLAG(IS_ANDROID)
#include "base/android/device_info.h"
#endif

#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
#include "components/autofill/core/browser/strike_databases/payments/fido_authentication_strike_database.h"
#endif

namespace autofill {
namespace {

using autofill_metrics::CreditCardFormEventLogger;
using ::base::ASCIIToUTF16;
using test::AsFullServerCard;
using test::AsVirtualCard;
using test::WithCvc;
using ::testing::_;
using ::testing::InSequence;
using ::testing::IsEmpty;
using ::testing::NiceMock;
using ::testing::Pointee;
using ::testing::Ref;

using PaymentsRpcCardType =
    payments::PaymentsAutofillClient::PaymentsRpcCardType;
using PaymentsRpcResult = payments::PaymentsAutofillClient::PaymentsRpcResult;

#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
std::string BytesToBase64(const std::vector<uint8_t>& bytes) {
  return base::Base64Encode(bytes);
}
#endif

}  // namespace
// The anonymous namespace needs to end here because of `friend`ships between
// the tests and the production code.

using CreditCardAccessManagerTest = CreditCardAccessManagerTestBase;

// Params of the
// CreditCardAccessManagerAuthFlowTest:
// -- bool masked_server_card_risk_based_auth_enabled;
class CreditCardAccessManagerAuthFlowTest
    : public testing::WithParamInterface<bool>,
      public CreditCardAccessManagerTestBase {
 public:
  CreditCardAccessManagerAuthFlowTest() = default;
  ~CreditCardAccessManagerAuthFlowTest() override = default;

  bool IsMaskedServerCardRiskBasedAuthEnabled() { return GetParam(); }

  void FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(
      const CreditCard* card,
      base::DictValue fido_request_options = base::DictValue()) {
    CreditCardAccessManagerTestBase::FetchCreditCard(card);
    if (!IsMaskedServerCardRiskBasedAuthEnabled()) {
      return;
    }
#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
    credit_card_access_manager().OnRiskBasedAuthenticationResponseReceived(
        CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse()
            .with_result(CreditCardRiskBasedAuthenticator::
                             RiskBasedAuthenticationResponse::Result::
                                 kAuthenticationRequired)
            .with_fido_request_options(std::move(fido_request_options))
            .with_context_token("fake context token"));
#endif
  }

 protected:
  void SetUp() override {
    CreditCardAccessManagerTestBase::SetUp();
    if (IsMaskedServerCardRiskBasedAuthEnabled()) {
#if !BUILDFLAG(IS_WIN) && !BUILDFLAG(IS_MAC) && !BUILDFLAG(IS_ANDROID)
      GTEST_SKIP() << "Skipping test because masked server card risk-based "
                      "flow should only happen on WIN, MAC or ANDROID";
#endif
    }
    feature_list_.InitWithFeatureState(
        features::kAutofillEnableFpanRiskBasedAuthentication,
        IsMaskedServerCardRiskBasedAuthEnabled());
  }

 private:
  base::test::ScopedFeatureList feature_list_;
};

INSTANTIATE_TEST_SUITE_P(,
                         CreditCardAccessManagerAuthFlowTest,
                         testing::Bool());

// Tests retrieving local cards.
TEST_F(CreditCardAccessManagerTest, FetchLocalCardSuccess) {
#if BUILDFLAG(IS_ANDROID)
  if (base::android::device_info::is_automotive()) {
    GTEST_SKIP() << "This test should not run on automotive.";
  }
#endif  // BUILDFLAG(IS_ANDROID)

  CreateLocalCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);
  PrepareToFetchCreditCardAndWaitForCallbacks();

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalSuccess(*card, *card, observer);
  credit_card_access_manager().AddObserver(&observer);
  FetchCreditCard(card);
  credit_card_access_manager().RemoveObserver(&observer);

  EXPECT_EQ(accessor().number(), kTestNumber16);
  EXPECT_EQ(accessor().cvc(), kTestCvc16);

  // There was no interactive authentication in this flow, so check that this
  // is signaled correctly.
  std::optional<NonInteractivePaymentMethodType> type =
      test_api(autofill_client()
                   .GetFormDataImporter()
                   ->GetPaymentsFormDataImporter())
          .payment_method_type_if_non_interactive_authentication_flow_completed();
  ASSERT_TRUE(type.has_value());
  ASSERT_EQ(type.value(), NonInteractivePaymentMethodType::kLocalCard);
}

// Tests that fetching a local card correctly updates the fetched payments data
// context in FormDataImporter. Exists to ensure crbug.com/448461590 stays
// fixed.
TEST_F(CreditCardAccessManagerTest, FetchLocalCard_UpdatesPaymentsContext) {
  int64_t instrument_id = 12345;
  CreditCard local_card = test::GetCreditCard();
  local_card.set_instrument_id(instrument_id);
  personal_data().payments_data_manager().AddCreditCard(local_card);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(
          local_card.guid());
  auto* form_data_importer = autofill_client().GetFormDataImporter();
  ASSERT_TRUE(form_data_importer);

  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCard(card);

  const auto& context = form_data_importer->GetPaymentsFormDataImporter()
                            .fetched_payments_data_context();
  EXPECT_EQ(context.fetched_card_instrument_id, instrument_id);
  ASSERT_TRUE(context.card_was_fetched_from_cache.has_value());
  EXPECT_FALSE(*context.card_was_fetched_from_cache);
}

// Tests that `CCAM::Observer::OnCreditCardAccessManagerDestroyed` is called
// when CCAM is destroyed.
TEST_F(CreditCardAccessManagerTest, CallsObserverOnDestruction) {
  NiceMock<MockCreditCardAccessManagerObserver> observer;
  EXPECT_CALL(observer, OnCreditCardAccessManagerDestroyed).WillOnce([&]() {
    credit_card_access_manager().RemoveObserver(&observer);
  });
  credit_card_access_manager().AddObserver(&observer);
  test_api(autofill_manager()).Reset();
}

// Tests that UpdateCreditCardFormEventLogger() correctly logs the number of
// local and server cards.
TEST_F(CreditCardAccessManagerTest, UpdateCreditCardFormEventLogger) {
  CreateLocalCard(kTestGUID, kTestNumber);
  personal_data().test_payments_data_manager().AddServerCreditCard(
      test::GetMaskedServerCardEnrolledIntoVirtualCardNumber());

  credit_card_access_manager().UpdateCreditCardFormEventLogger();

  EXPECT_EQ(autofill_metrics::test_api(
                autofill_manager().GetCreditCardFormEventLogger())
                .local_record_type_count(),
            1u);
  EXPECT_EQ(autofill_metrics::test_api(
                autofill_manager().GetCreditCardFormEventLogger())
                .server_record_type_count(),
            1u);
}

// Ensures that FetchCreditCard() returns the full PAN upon a successful
// response from payments.
TEST_P(CreditCardAccessManagerAuthFlowTest, FetchServerCardCVCSuccess) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);
  base::HistogramTester histogram_tester;
  std::string flow_events_histogram_name = "Autofill.BetterAuth.FlowEvents.Cvc";
  PrepareToFetchCreditCardAndWaitForCallbacks();

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalSuccess(*card, AsFullServerCard(*card), observer);

  credit_card_access_manager().AddObserver(&observer);
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);

  histogram_tester.ExpectUniqueSample(
      flow_events_histogram_name,
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptShown, 1);

  EXPECT_TRUE(GetRealPanForCVCAuth(PaymentsRpcResult::kSuccess, kTestNumber));
  credit_card_access_manager().RemoveObserver(&observer);
  EXPECT_EQ(accessor().number(), kTestNumber16);
  EXPECT_EQ(accessor().cvc(), kTestCvc16);

  histogram_tester.ExpectBucketCount(
      flow_events_histogram_name,
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptCompleted, 1);
  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.ServerCard.Attempt", true, 1);

  // Expect that we did not signal that there was no interactive
  // authentication.
  EXPECT_FALSE(
      test_api(autofill_client()
                   .GetFormDataImporter()
                   ->GetPaymentsFormDataImporter())
          .payment_method_type_if_non_interactive_authentication_flow_completed()
          .has_value());
}

// Ensures that FetchCreditCard() returns a failure upon a negative response
// from the server.
TEST_P(CreditCardAccessManagerAuthFlowTest, FetchServerCardCVCNetworkError) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalFailure(*card, observer);

  credit_card_access_manager().AddObserver(&observer);
  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);
  EXPECT_TRUE(
      GetRealPanForCVCAuth(PaymentsRpcResult::kNetworkError, std::string()));
  credit_card_access_manager().RemoveObserver(&observer);

  EXPECT_THAT(accessor().number(), IsEmpty());
}

// Ensures that FetchCreditCard() returns a failure upon a negative response
// from the server.
TEST_P(CreditCardAccessManagerAuthFlowTest,
       FetchServerCardCVCPermanentFailure) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalFailure(*card, observer);

  credit_card_access_manager().AddObserver(&observer);
  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);
  EXPECT_TRUE(GetRealPanForCVCAuth(PaymentsRpcResult::kPermanentFailure,
                                   std::string()));
  credit_card_access_manager().RemoveObserver(&observer);

  EXPECT_THAT(accessor().number(), IsEmpty());
}

// Tests that the observer receives `OnCreditCardFetchFailed` events for
// retrievals that not completed on `CreditCardAccessManager` destruction.
TEST_P(CreditCardAccessManagerAuthFlowTest, ResetsOnDestruction) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalFailure(*card, observer);
  EXPECT_CALL(observer, OnCreditCardAccessManagerDestroyed).WillOnce([&]() {
    credit_card_access_manager().RemoveObserver(&observer);
  });

  credit_card_access_manager().AddObserver(&observer);
  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);

  test_api(autofill_manager()).Reset();
}

// Ensures that a "try again" response from payments does not end the flow.
TEST_P(CreditCardAccessManagerAuthFlowTest, FetchServerCardCVCTryAgainFailure) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalSuccess(*card, AsFullServerCard(*card), observer);

  credit_card_access_manager().AddObserver(&observer);
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);

  EXPECT_TRUE(
      GetRealPanForCVCAuth(PaymentsRpcResult::kTryAgainFailure, std::string()));
  EXPECT_TRUE(GetRealPanForCVCAuth(PaymentsRpcResult::kSuccess, kTestNumber));
  credit_card_access_manager().RemoveObserver(&observer);

  EXPECT_EQ(accessor().number(), kTestNumber16);
  EXPECT_EQ(accessor().cvc(), kTestCvc16);
}
#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
// Ensures that FetchCreditCard() returns the full PAN upon a successful
// WebAuthn verification and response from payments.
// Ensures that CVC filling gets logged after FIDO success if the card has CVC.
// Ensures that CVC filling doesn't get logged after FIDO success if the card
// doesn't have CVC.
// Ensures that CVC filling gets logged if a card with CVC is retrieved with
// non-interactive authentication.
TEST_F(CreditCardAccessManagerTest,
       LogCvcFillingWithoutInteractiveAuthentication) {
  base::HistogramTester histogram_tester;
  CreditCard local_card = WithCvc(test::GetCreditCard());
  personal_data().payments_data_manager().AddCreditCard(local_card);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(
          local_card.guid());

  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCard(card);

  histogram_tester.ExpectUniqueSample(
      "Autofill.CvcStorage.CvcFilling.LocalCard",
      autofill_metrics::CvcFillingFlowType::kNoInteractiveAuthentication, 1);
}

// Ensures that CVC filling doesn't get logged if a card without CVC is
// retrieved with non-interactive authentication
TEST_F(CreditCardAccessManagerTest,
       DoNotLogCvcFillingWithoutInteractiveAuthentication) {
  base::HistogramTester histogram_tester;
  CreditCard local_card = test::GetCreditCard();
  personal_data().payments_data_manager().AddCreditCard(local_card);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(
          local_card.guid());

  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCard(card);

  histogram_tester.ExpectUniqueSample(
      "Autofill.CvcStorage.CvcFilling.LocalCard",
      autofill_metrics::CvcFillingFlowType::kNoInteractiveAuthentication, 0);
}

// Ensures that accessor retrieve empty CVC upon a successful
// WebAuthn verification and response from payments using masked server card
// without CVC.
// Ensures that FetchCreditCard() returns the full PAN upon a successful
// WebAuthn verification and response from payments.
// Ensures that CVC prompt is invoked after WebAuthn fails.
// Ensures that CVC prompt is invoked after payments returns an error from
// GetRealPan via FIDO.
// Ensures WebAuthn call is not made if Request Options is missing a Credential
// ID, and falls back to CVC.
// Ensures that CVC prompt is invoked when the pre-flight call to Google
// Payments times out.
// Ensures whether user choose a masked server card before or after the
// preflight call is returned is correctly logged.
// Ensures that falling back to CVC because of preflight timeout is correctly
// logged.
// Ensures that use of a server card that is not enrolled into FIDO invokes
// authorization flow when user is opted-in.
// Ensures that the use of a server card that is not enrolled into FIDO fills
// the form if the user is opted-in to FIDO but no request options are present.
// Ensures that use of a server card that is not enrolled into FIDO fills the
// form if the user is opted-in to FIDO but the request options are invalid.
// Ensures expired cards always invoke a CVC prompt instead of WebAuthn.
#if BUILDFLAG(IS_ANDROID)
// Ensures that the WebAuthn verification prompt is invoked after user opts in
// on unmask card checkbox.
// Ensures that the card is filled into the form if the request options returned
// are invalid when the user opts in through the checkbox.
// Ensures that the failed user verification disallows enrollment.
// Ensures that enrollment does not happen if the server returns a failure.
// Ensures that enrollment does not happen if user unchecking the opt-in
// checkbox.
// Ensures that opting-in through settings page on Android successfully sends an
// opt-in request the next time the user downstreams a card.
#else   // BUILDFLAG(IS_ANDROID)
// Ensures that the WebAuthn enrollment prompt is invoked after user opts in. In
// this case, the user is not yet enrolled server-side, and thus receives
// |creation_options|.
// Ensures that the correct number of strikes are added when the user declines
// the WebAuthn offer.
// Ensures that the correct number of strikes are added when the user declines
// the WebAuthn offer.
// Ensures that the correct number of strikes are added when the user fails to
// complete user-verification for an opt-in attempt.
// Ensures that the WebAuthn enrollment prompt is invoked after user opts in. In
// this case, the user is already enrolled server-side, and thus receives
// |request_options|.
#endif  // BUILDFLAG(IS_ANDROID)

// Ensure that when unmask detail response is delayed, we will automatically
// fall back to CVC even if local pref and Payments mismatch.
// TODO(crbug.com/40707930) Debug issues and re-enable this test on MacOS.
#if !BUILDFLAG(IS_APPLE)
// Ensures that PrepareToFetchCreditCard() is properly rate limited.
#endif  // !BUILDFLAG(IS_APPLE)
#endif  // BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)

// Ensures that UnmaskAuthFlowEvents also log to a ".ServerCard" subhistogram
// when a masked server card is selected.
TEST_P(CreditCardAccessManagerAuthFlowTest,
       UnmaskAuthFlowEvent_AlsoLogsServerCardSubhistogram) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);
  base::HistogramTester histogram_tester;
  std::string flow_events_histogram_name =
      "Autofill.BetterAuth.FlowEvents.Cvc.ServerCard";

  PrepareToFetchCreditCardAndWaitForCallbacks();
  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);

  histogram_tester.ExpectUniqueSample(
      flow_events_histogram_name,
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptShown, 1);

  EXPECT_TRUE(GetRealPanForCVCAuth(PaymentsRpcResult::kSuccess, kTestNumber));

  histogram_tester.ExpectBucketCount(
      flow_events_histogram_name,
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptCompleted, 1);
}

// Ensures that |is_authentication_in_progress_| is set correctly.
TEST_P(CreditCardAccessManagerAuthFlowTest, AuthenticationInProgress) {
  CreateServerCard(kTestGUID, kTestNumber);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  EXPECT_FALSE(IsAuthenticationInProgress());

  FetchCreditCardAndCompleteRiskBasedAuthIfAvailable(card);

  EXPECT_TRUE(IsAuthenticationInProgress());
  EXPECT_TRUE(GetRealPanForCVCAuth(PaymentsRpcResult::kSuccess, kTestNumber));
  EXPECT_FALSE(IsAuthenticationInProgress());
}

// Ensures that the use of |unmasked_card_cache_| is set and logged correctly.
TEST_F(CreditCardAccessManagerTest, FetchCreditCardUsesUnmaskedCardCache) {
  base::HistogramTester histogram_tester;
  CreateServerCard(kTestGUID, kTestNumber);
  CreditCard masked_card =
      *personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  // Mock out that the card has become unmasked and cached.
  CreditCard unmasked_card = AsFullServerCard(masked_card);
  credit_card_access_manager().CacheUnmaskedCardInfo(unmasked_card, kTestCvc16);

  // Now fetch the masked credit card - this should use the cached unmasked
  // version.
  FetchCreditCard(&masked_card);

  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.ServerCard.Result.UnspecifiedFlowType",
      autofill_metrics::ServerCardUnmaskResult::kLocalCacheHit, 1);

  FetchCreditCard(&masked_card);

  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.ServerCard.Result.UnspecifiedFlowType",
      autofill_metrics::ServerCardUnmaskResult::kLocalCacheHit, 2);

  // Create a virtual card.
  CreditCard virtual_card;
  test::SetCreditCardInfo(&virtual_card, "Elvis Presley", kTestNumber,
                          test::NextMonth().c_str(), test::NextYear().c_str(),
                          "1");
  virtual_card = AsVirtualCard(virtual_card);
  credit_card_access_manager().CacheUnmaskedCardInfo(virtual_card, kTestCvc16);

  // Mocks that user selects the virtual card option of the masked card.
  masked_card = AsVirtualCard(masked_card);
  FetchCreditCard(&masked_card);

  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.UnspecifiedFlowType",
      autofill_metrics::ServerCardUnmaskResult::kLocalCacheHit, 1);
}

TEST_F(CreditCardAccessManagerTest, GetCachedUnmaskedCards) {
  // Assert that there are no cards cached initially.
  EXPECT_EQ(credit_card_access_manager().GetCachedUnmaskedCards().size(), 0U);

  CreditCard unmasked_card = AsFullServerCard(
      *CreateServerCard(kTestGUID, kTestNumber, kTestServerId));
  CreateServerCard(kTestGUID2, kTestNumber2, kTestServerId2);
  // Add a card to the cache.
  credit_card_access_manager().CacheUnmaskedCardInfo(unmasked_card, kTestCvc16);

  // Verify that only the card added to the cache is returned.
  ASSERT_EQ(credit_card_access_manager().GetCachedUnmaskedCards().size(), 1U);
  EXPECT_EQ(unmasked_card,
            credit_card_access_manager().GetCachedUnmaskedCards()[0]->card);
}

TEST_F(CreditCardAccessManagerTest, IsCardPresentInUnmaskedCache) {
  CreditCard unmasked_card = AsFullServerCard(
      *CreateServerCard(kTestGUID, kTestNumber, kTestServerId));
  CreateServerCard(kTestGUID2, kTestNumber2, kTestServerId2);
  // Add a card to the cache.
  credit_card_access_manager().CacheUnmaskedCardInfo(unmasked_card, kTestCvc16);

  // Verify that only one card is present in the cache.
  EXPECT_TRUE(
      credit_card_access_manager().IsCardPresentInUnmaskedCache(unmasked_card));
  EXPECT_FALSE(credit_card_access_manager().IsCardPresentInUnmaskedCache(
      *personal_data().payments_data_manager().GetCreditCardByGUID(
          kTestGUID2)));
}

TEST_F(CreditCardAccessManagerTest, IsVirtualCardPresentInUnmaskedCache) {
  CreditCard virtual_card =
      AsVirtualCard(*CreateServerCard(kTestGUID, kTestNumber, kTestServerId));

  // Add the virtual card to the cache.
  credit_card_access_manager().CacheUnmaskedCardInfo(virtual_card, kTestCvc16);

  // Verify that the virtual card is present in the cache.
  EXPECT_TRUE(
      credit_card_access_manager().IsCardPresentInUnmaskedCache(virtual_card));
}

TEST_F(CreditCardAccessManagerTest,
       RiskBasedVirtualCardUnmasking_Success_VirtualCards) {
  base::HistogramTester histogram_tester;

#if BUILDFLAG(IS_ANDROID)
  if (base::android::device_info::is_automotive()) {
    GTEST_SKIP() << "This test should not run on automotive.";
  }
#endif  // BUILDFLAG(IS_ANDROID)

  CreditCard server_card =
      AsVirtualCard(*CreateServerCard(kTestGUID, kTestNumber, kTestServerId));
  CreditCard virtual_card = AsVirtualCard(
      *personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID));
  virtual_card.set_cvc(u"321");

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalSuccess(server_card, virtual_card, observer);
  credit_card_access_manager().AddObserver(&observer);

  FetchCreditCard(&server_card);

  // This checks risk-based authentication flow is successfully invoked,
  // because it is always the very first authentication flow in a VCN
  // unmasking flow.
  EXPECT_TRUE(autofill_client()
                  .GetPaymentsAutofillClient()
                  ->risk_based_authentication_invoked());

  credit_card_access_manager().OnRiskBasedAuthenticationResponseReceived(
      CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse()
          .with_result(CreditCardRiskBasedAuthenticator::
                           RiskBasedAuthenticationResponse::Result::
                               kNoAuthenticationRequired)
          .with_card(virtual_card));
  credit_card_access_manager().RemoveObserver(&observer);

  // Ensure the accessor received the correct response.
  EXPECT_EQ(accessor().number(), u"4234567890123456");
  EXPECT_EQ(accessor().cvc(), u"321");
  EXPECT_EQ(accessor().expiry_month(), base::UTF8ToUTF16(test::NextMonth()));
  EXPECT_EQ(accessor().expiry_year(), base::UTF8ToUTF16(test::NextYear()));

  // There was no interactive authentication in this flow, so check that this
  // is signaled correctly.
  std::optional<NonInteractivePaymentMethodType> type =
      test_api(autofill_client()
                   .GetFormDataImporter()
                   ->GetPaymentsFormDataImporter())
          .payment_method_type_if_non_interactive_authentication_flow_completed();
  EXPECT_THAT(type,
              testing::Optional(NonInteractivePaymentMethodType::kVirtualCard));

  // Expect the metrics are logged correctly.
  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Attempt", true, 1);
  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.RiskBased",
      autofill_metrics::ServerCardUnmaskResult::kRiskBasedUnmasked, 1);
}

// Ensures the virtual card risk-based unmasking response is handled correctly
// and authentication is delegated to the OTP authenticator, when only the OTP
// challenge option is returned.
// Ensures the virtual card risk-based unmasking response is handled correctly
// and authentication is delegated to the CVC authenticator, when only the CVC
// challenge option is returned.
// Ensures the virtual card risk-based unmasking flow type is set to
// kThreeDomainSecure when only the 3DS challenge option is returned.
TEST_F(CreditCardAccessManagerTest,
       RiskBasedVirtualCardUnmasking_Only3dsChallengeReturned) {
  base::HistogramTester histogram_tester;
  CreditCard virtual_card =
      AsVirtualCard(*CreateServerCard(kTestGUID, kTestNumber, kTestServerId));
  FetchCreditCard(&virtual_card);

  EXPECT_CALL(*static_cast<payments::MockPaymentsWindowManager*>(
                  autofill_client()
                      .GetPaymentsAutofillClient()
                      ->GetPaymentsWindowManager()),
              InitVcn3dsAuthentication)
      .WillOnce([&](payments::PaymentsWindowManager::Vcn3dsContext context) {
        EXPECT_EQ(context.context_token, "fake_context_token");
        EXPECT_EQ(context.card, virtual_card);
        EXPECT_EQ(context.challenge_option.type,
                  CardUnmaskChallengeOptionType::kThreeDomainSecure);
        EXPECT_FALSE(context.user_consent_already_given);
      });

  CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse response;
  response.context_token = "fake_context_token";
  response.result = CreditCardRiskBasedAuthenticator::
      RiskBasedAuthenticationResponse::Result::kAuthenticationRequired;
  response.card_unmask_challenge_options = test::GetCardUnmaskChallengeOptions(
      {CardUnmaskChallengeOptionType::kThreeDomainSecure});

  credit_card_access_manager().OnRiskBasedAuthenticationResponseReceived(
      response);

  // If VCN 3DS is the only challenge option returned, verify that flow type is
  // kThreeDomainSecure.
  EXPECT_EQ(GetUnmaskAuthFlowType(), UnmaskAuthFlowType::kThreeDomainSecure);
  histogram_tester.ExpectUniqueSample(
      "Autofill.BetterAuth.FlowEvents.ThreeDomainSecure",
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptShown, 1);
}

// Ensures the `kCardInfoRetrievalEnrolledUnmaskProgressUi` is set if
// `card_info_retrieval_enrollment_state` is enrolled.
TEST_F(CreditCardAccessManagerTest, CardInfoRetrievalEnrolledCardUnmasking) {
  base::test::ScopedFeatureList scoped_feature_list{
      features::kAutofillEnableFpanRiskBasedAuthentication};
  base::HistogramTester histogram_tester;
  CreditCard server_card = test::GetMaskedServerCard();
  server_card.set_guid(kTestGUID);
  server_card.set_card_info_retrieval_enrollment_state(
      CreditCard::CardInfoRetrievalEnrollmentState::kRetrievalEnrolled);
  personal_data().test_payments_data_manager().AddServerCreditCard(server_card);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  FetchCreditCard(card);

  EXPECT_EQ(autofill_client()
                .GetPaymentsAutofillClient()
                ->autofill_progress_dialog_type(),
            AutofillProgressUiType::kCardInfoRetrievalEnrolledUnmaskProgressUi);
}

// Ensures the `kCardInfoRetrievalEnrolledUnmaskProgressUi` is not set if
// `card_info_retrieval_enrollment_state` is not enrolled.
TEST_F(CreditCardAccessManagerTest,
       CardInfoRetrievalEnrolledCardUnmaskingDisabled) {
  base::test::ScopedFeatureList scoped_feature_list;
  scoped_feature_list.InitAndDisableFeature(
      features::kAutofillEnableFpanRiskBasedAuthentication);

  base::HistogramTester histogram_tester;
  CreditCard server_card = test::GetMaskedServerCard();
  server_card.set_guid(kTestGUID);
  server_card.set_card_info_retrieval_enrollment_state(
      CreditCard::CardInfoRetrievalEnrollmentState::kRetrievalUnspecified);
  personal_data().test_payments_data_manager().AddServerCreditCard(server_card);
  const CreditCard* card =
      personal_data().payments_data_manager().GetCreditCardByGUID(kTestGUID);

  FetchCreditCard(card);

  // Ensures CreditCardRiskBasedAuthenticator::Authenticate is not invoked.
  ASSERT_FALSE(autofill_client()
                   .GetPaymentsAutofillClient()
                   ->risk_based_authentication_invoked());
}

// Ensures the virtual card risk-based unmasking response is handled correctly
// and authentication is delegated to the correct authenticator when multiple
// challenge options are returned.
#if !BUILDFLAG(IS_IOS)
// Test that a success response for a VCN 3DS authentication is handled
// correctly and notifies the caller with the proper fields set, and both the
// authentication unmasked server card result and prompt completed better auth
// flow event metric buckets are logged to.
TEST_F(CreditCardAccessManagerTest,
       VirtualCardUnmasking_3dsResponseReceived_Success) {
  // Set up the test.
  base::HistogramTester histogram_tester;
  CreditCard card = test::GetVirtualCard();
  FetchCreditCard(&card);
  test_api(credit_card_access_manager())
      .set_unmask_auth_flow_type(UnmaskAuthFlowType::kThreeDomainSecure);
  payments::PaymentsWindowManager::Vcn3dsAuthenticationResponse response;
  response.card = card;
  response.result =
      payments::PaymentsWindowManager::Vcn3dsAuthenticationResult::kSuccess;

  // Mock the VCN 3DS authentication response.
  test_api(credit_card_access_manager())
      .OnVcn3dsAuthenticationComplete(response);

  // Check that `accessor_` was triggered with the expected values.
  EXPECT_EQ(accessor().number(), response.card->number());
  EXPECT_EQ(accessor().cvc(), response.card->cvc());
  EXPECT_FALSE(
      test_api(credit_card_access_manager()).is_authentication_in_progress());
  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.ThreeDomainSecure",
      autofill_metrics::ServerCardUnmaskResult::kAuthenticationUnmasked, 1);
  histogram_tester.ExpectUniqueSample(
      "Autofill.BetterAuth.FlowEvents.ThreeDomainSecure",
      CreditCardFormEventLogger::UnmaskAuthFlowEvent::kPromptCompleted, 1);
}

// Test that a failure response for a VCN 3DS authentication is handled
// correctly and notifies the caller with the proper fields set, and the virtual
// card retrieval error server card unmask result metric bucket is logged to.
TEST_F(CreditCardAccessManagerTest,
       VirtualCardUnmasking_3dsResponseReceived_AuthenticationError) {
  // Set up the test.
  base::HistogramTester histogram_tester;
  CreditCard card = test::GetVirtualCard();
  FetchCreditCard(&card);
  payments::PaymentsWindowManager::Vcn3dsAuthenticationResponse response;
  response.result = payments::PaymentsWindowManager::
      Vcn3dsAuthenticationResult::kAuthenticationFailed;

  // Mock the VCN 3DS authentication response.
  test_api(credit_card_access_manager())
      .OnVcn3dsAuthenticationComplete(response);

  EXPECT_FALSE(
      test_api(credit_card_access_manager()).is_authentication_in_progress());
  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.ThreeDomainSecure",
      autofill_metrics::ServerCardUnmaskResult::kVirtualCardRetrievalError, 1);
}

// Test that the user cancelling a VCN 3DS authentication is handled correctly
// and notifies the caller with the proper fields set, and the flow cancelled
// result metric bucket is logged to.
TEST_F(
    CreditCardAccessManagerTest,
    VirtualCardUnmasking_3dsResponseReceived_AuthenticationNotCompletedError) {
  // Set up the test.
  base::HistogramTester histogram_tester;
  CreditCard card = test::GetVirtualCard();

  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalFailure(card, observer);

  credit_card_access_manager().AddObserver(&observer);
  FetchCreditCard(&card);
  payments::PaymentsWindowManager::Vcn3dsAuthenticationResponse response;
  response.result = payments::PaymentsWindowManager::
      Vcn3dsAuthenticationResult::kAuthenticationNotCompleted;

  // Mock the VCN 3DS authentication response.
  test_api(credit_card_access_manager())
      .OnVcn3dsAuthenticationComplete(response);
  credit_card_access_manager().RemoveObserver(&observer);

  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.ThreeDomainSecure",
      autofill_metrics::ServerCardUnmaskResult::kFlowCancelled, 1);
}

#if BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
// Ensures that the virtual card risk-based unmasking response is handled
// correctly and authentication is delegated to the FIDO authenticator, when
// only the FIDO challenge options is returned.
// Ensures that the virtual card risk-based unmasking response is handled
// correctly and authentication is delegated to the FIDO authenticator, when
// both FIDO and OTP challenge options are returned.
// Ensures that the virtual card risk-based unmasking response is handled
// correctly and authentication is delegated to the OTP authenticator, when both
// FIDO and OTP challenge options are returned but FIDO local preference is not
// opted in.
// Ensures that the virtual card risk-based unmasking response is handled
// correctly and authentication is delegated first to the FIDO authenticator,
// when both FIDO and OTP challenge options are returned, but fall back to OTP
// authentication if FIDO failed.
// Ensures that the virtual card risk-based unmasking response is handled
// correctly if there is only FIDO option returned by the server but the user
// is not opted in.
#endif  // BUILDFLAG(IS_WIN) || BUILDFLAG(IS_MAC) || BUILDFLAG(IS_ANDROID)
#endif  // !BUILDFLAG(IS_IOS)

// Ensures that the virtual card risk-based unmasking response is handled
// correctly if there is no challenge option returned by the server.
// Ensures that the virtual card risk-based unmasking response is handled
// correctly if there is a virtual card retrieval error.
TEST_F(CreditCardAccessManagerTest,
       RiskBasedVirtualCardUnmasking_Failure_MerchantOptedOut) {
  base::HistogramTester histogram_tester;
  CreditCard virtual_card =
      AsVirtualCard(*CreateServerCard(kTestGUID, kTestNumber, kTestServerId));
  NiceMock<MockCreditCardAccessManagerObserver> observer;
  ExpectCardRetrievalFailure(virtual_card, observer);

  credit_card_access_manager().AddObserver(&observer);
  FetchCreditCard(&virtual_card);

  AutofillErrorDialogContext autofill_error_dialog_context;
  autofill_error_dialog_context.server_returned_title =
      "test_server_returned_title";
  autofill_error_dialog_context.server_returned_description =
      "test_server_returned_description";

  CreditCardRiskBasedAuthenticator::RiskBasedAuthenticationResponse response;
  response.error_dialog_context = autofill_error_dialog_context;
  response.result = CreditCardRiskBasedAuthenticator::
      RiskBasedAuthenticationResponse::Result::kVirtualCardRetrievalError;
  credit_card_access_manager().OnRiskBasedAuthenticationResponseReceived(
      response);
  credit_card_access_manager().RemoveObserver(&observer);

  EXPECT_TRUE(autofill_client()
                  .GetPaymentsAutofillClient()
                  ->autofill_error_dialog_shown());
  const AutofillErrorDialogContext& displayed_error_dialog_context =
      autofill_client()
          .GetPaymentsAutofillClient()
          ->autofill_error_dialog_context();
  EXPECT_EQ(*displayed_error_dialog_context.server_returned_title,
            *autofill_error_dialog_context.server_returned_title);
  EXPECT_EQ(*displayed_error_dialog_context.server_returned_description,
            *autofill_error_dialog_context.server_returned_description);

  histogram_tester.ExpectUniqueSample(
      "Autofill.ServerCardUnmask.VirtualCard.Result.RiskBased",
      autofill_metrics::ServerCardUnmaskResult::kVirtualCardRetrievalError, 1);
}

// Test that the CreditCardAccessManager's destructor resets the record type of
// the card that had no interactive authentication flows completed in the
// associated FormDataImporter.
TEST_F(CreditCardAccessManagerTest, DestructorResetsCardIdentifier) {
  payments::PaymentsFormDataImporter& payments_form_data_importer =
      autofill_client().GetFormDataImporter()->GetPaymentsFormDataImporter();
  payments_form_data_importer
      .SetPaymentMethodTypeIfNonInteractiveAuthenticationFlowCompleted(
          NonInteractivePaymentMethodType::kLocalCard);
  EXPECT_TRUE(
      test_api(payments_form_data_importer)
          .payment_method_type_if_non_interactive_authentication_flow_completed()
          .has_value());
  DeleteAutofillDriver(autofill_driver());
  EXPECT_FALSE(
      test_api(payments_form_data_importer)
          .payment_method_type_if_non_interactive_authentication_flow_completed()
          .has_value());
}

TEST_F(CreditCardAccessManagerTest, InvokeVirtualCardEnrollmentPreflightCall) {
  auto virtual_card_enrollment_manager =
      std::make_unique<MockVirtualCardEnrollmentManager>(
          &personal_data().payments_data_manager(),
          static_cast<payments::MultipleRequestPaymentsNetworkInterface*>(
              autofill_client()
                  .GetPaymentsAutofillClient()
                  ->GetMultipleRequestPaymentsNetworkInterface()),
          &autofill_client());
  autofill_client()
      .GetPaymentsAutofillClient()
      ->set_virtual_card_enrollment_manager(
          std::move(virtual_card_enrollment_manager));
  CreditCard card = test::GetMaskedServerCard();
  card.set_virtual_card_enrollment_state(
      CreditCard::VirtualCardEnrollmentState::kUnenrolledAndEligible);
  personal_data().test_payments_data_manager().AddServerCreditCard(card);
  EXPECT_CALL(*static_cast<MockVirtualCardEnrollmentManager*>(
                  autofill_client()
                      .GetPaymentsAutofillClient()
                      ->GetVirtualCardEnrollmentManager()),
              InitVirtualCardEnroll);

  PrepareToFetchCreditCardAndWaitForCallbacks();
  CreditCardAccessManagerTestBase::FetchCreditCard(&card);
}

TEST_F(CreditCardAccessManagerTest,
       DoNotInvokeVirtualCardEnrollmentPreflightCall_CardNotEligible) {
  auto virtual_card_enrollment_manager =
      std::make_unique<MockVirtualCardEnrollmentManager>(
          &personal_data().payments_data_manager(),
          static_cast<payments::MultipleRequestPaymentsNetworkInterface*>(
              autofill_client()
                  .GetPaymentsAutofillClient()
                  ->GetMultipleRequestPaymentsNetworkInterface()),
          &autofill_client());
  autofill_client()
      .GetPaymentsAutofillClient()
      ->set_virtual_card_enrollment_manager(
          std::move(virtual_card_enrollment_manager));
  CreditCard card = test::GetMaskedServerCard();
  card.set_virtual_card_enrollment_state(
      CreditCard::VirtualCardEnrollmentState::kUnenrolledAndNotEligible);
  personal_data().test_payments_data_manager().AddServerCreditCard(card);
  EXPECT_CALL(*static_cast<MockVirtualCardEnrollmentManager*>(
                  autofill_client()
                      .GetPaymentsAutofillClient()
                      ->GetVirtualCardEnrollmentManager()),
              InitVirtualCardEnroll)
      .Times(0);

  PrepareToFetchCreditCardAndWaitForCallbacks();
  CreditCardAccessManagerTestBase::FetchCreditCard(&card);
}

// Test fixture for verifying that the virtual card enrollment preflight call
// respects the virtual card enrollment strike database. The test parameter
// controls whether `kAutofillFixVcnStrikeDatabaseFallback` is enabled.
class CreditCardAccessManagerVcnStrikeDatabaseFallbackTest
    : public CreditCardAccessManagerTest,
      public testing::WithParamInterface<bool> {
 public:
  CreditCardAccessManagerVcnStrikeDatabaseFallbackTest() {
    feature_list_.InitWithFeatureState(
        features::kAutofillFixVcnStrikeDatabaseFallback, IsFixEnabled());
  }

  bool IsFixEnabled() const { return GetParam(); }

 protected:
  void SetUp() override {
    CreditCardAccessManagerTest::SetUp();
    autofill_client()
        .GetPaymentsAutofillClient()
        ->set_virtual_card_enrollment_manager(
            std::make_unique<MockVirtualCardEnrollmentManager>(
                &personal_data().payments_data_manager(),
                static_cast<payments::MultipleRequestPaymentsNetworkInterface*>(
                    autofill_client()
                        .GetPaymentsAutofillClient()
                        ->GetMultipleRequestPaymentsNetworkInterface()),
                &autofill_client()));
    card_ = test::GetMaskedServerCard();
    card_.set_virtual_card_enrollment_state(
        CreditCard::VirtualCardEnrollmentState::kUnenrolledAndEligible);
    personal_data().test_payments_data_manager().AddServerCreditCard(card_);
  }

  MockVirtualCardEnrollmentManager& virtual_card_enrollment_manager() {
    return *static_cast<MockVirtualCardEnrollmentManager*>(
        autofill_client()
            .GetPaymentsAutofillClient()
            ->GetVirtualCardEnrollmentManager());
  }

  void AddVirtualCardEnrollmentStrikes(int num_strikes) {
    for (int i = 0; i < num_strikes; ++i) {
      virtual_card_enrollment_manager()
          .AddStrikeToBlockOfferingVirtualCardEnrollment(
              base::NumberToString(card_.instrument_id()));
    }
  }

  int GetVirtualCardEnrollmentMaxStrikesLimit() {
    return test_api(virtual_card_enrollment_manager())
        .GetVirtualCardEnrollmentStrikeDatabase()
        ->GetMaxStrikesLimit();
  }

  void FetchCard() {
    PrepareToFetchCreditCardAndWaitForCallbacks();
    CreditCardAccessManagerTestBase::FetchCreditCard(&card_);
  }

  CreditCard card_;

 private:
  base::test::ScopedFeatureList feature_list_;
};

INSTANTIATE_TEST_SUITE_P(,
                         CreditCardAccessManagerVcnStrikeDatabaseFallbackTest,
                         testing::Bool());

// Tests that the preflight call is invoked for an eligible card with no
// strikes, regardless of whether the fix is enabled.
TEST_P(CreditCardAccessManagerVcnStrikeDatabaseFallbackTest,
       NoStrikes_InvokesPreflightCall) {
  EXPECT_CALL(virtual_card_enrollment_manager(),
              InitVirtualCardEnroll(_, VirtualCardEnrollmentSource::kDownstream,
                                    _, _, _, _));

  FetchCard();
}

// Tests that the preflight call is not invoked for a card that has reached the
// max strike limit, only if the fix is enabled.
TEST_P(CreditCardAccessManagerVcnStrikeDatabaseFallbackTest,
       MaxStrikesReached_DoesNotInvokePreflightCallOnlyIfFixEnabled) {
  AddVirtualCardEnrollmentStrikes(GetVirtualCardEnrollmentMaxStrikesLimit());
  base::HistogramTester histogram_tester;

  EXPECT_CALL(virtual_card_enrollment_manager(), InitVirtualCardEnroll)
      .Times(IsFixEnabled() ? 0 : 1);

  FetchCard();
  histogram_tester.ExpectBucketCount(
      "Autofill.StrikeDatabase.VirtualCardEnrollmentNotOfferedDueToMaxStrikes",
      VirtualCardEnrollmentSource::kDownstream, IsFixEnabled() ? 1 : 0);
}

// Tests that the preflight call is not invoked for a card whose required delay
// since the last strike has not passed, only if the fix is enabled.
TEST_P(CreditCardAccessManagerVcnStrikeDatabaseFallbackTest,
       RequiredDelayNotPassed_DoesNotInvokePreflightCallOnlyIfFixEnabled) {
  AddVirtualCardEnrollmentStrikes(1);
  base::HistogramTester histogram_tester;

  EXPECT_CALL(virtual_card_enrollment_manager(), InitVirtualCardEnroll)
      .Times(IsFixEnabled() ? 0 : 1);

  FetchCard();
  histogram_tester.ExpectBucketCount(
      "Autofill.StrikeDatabase."
      "VirtualCardEnrollmentNotOfferedDueToRequiredDelay",
      VirtualCardEnrollmentSource::kDownstream, IsFixEnabled() ? 1 : 0);
}

// Tests that the preflight call is not invoked for a card that is not eligible
// for virtual card enrollment, regardless of whether the fix is enabled.
TEST_P(CreditCardAccessManagerVcnStrikeDatabaseFallbackTest,
       CardNotEligible_DoesNotInvokePreflightCall) {
  card_.set_virtual_card_enrollment_state(
      CreditCard::VirtualCardEnrollmentState::kUnenrolledAndNotEligible);

  EXPECT_CALL(virtual_card_enrollment_manager(), InitVirtualCardEnroll)
      .Times(0);

  FetchCard();
}

class CreditCardAccessManagerOpaqueTokenTest
    : public CreditCardAccessManagerTest {
 protected:
  payments::MockMultipleRequestPaymentsNetworkInterface& network_interface() {
    return *payments_autofill_client()
                .GetMultipleRequestPaymentsNetworkInterface();
  }

  std::optional<CreditCard> RetrieveCard(const std::string& opaque_token) {
    base::test::TestFuture<std::optional<CreditCard>> future;
    credit_card_access_manager().RetrieveCreditCardForOpaqueToken(
        opaque_token, future.GetCallback());
    return future.Take();
  }

  // Expects exactly one GetDataForAgent request for `opaque_token` and responds
  // with `result` and `response_details`.
  void ExpectRequestAndRespond(
      const std::string& opaque_token,
      PaymentsRpcResult result,
      const payments::GetDataForAgentResponseDetails& response_details) {
    EXPECT_CALL(network_interface(),
                GetDataForAgent(
                    testing::Field(
                        &payments::GetDataForAgentRequestDetails::opaque_token,
                        opaque_token),
                    _))
        .WillOnce([result, response_details](
                      const payments::GetDataForAgentRequestDetails&,
                      base::OnceCallback<void(
                          PaymentsRpcResult,
                          const payments::GetDataForAgentResponseDetails&)>
                          callback) {
          // base::test::RunOnceCallback() can't be used here: inside
          // testing::DoAll() it only gets a const reference to the callback.
          std::move(callback).Run(result, response_details);
          return payments::RequestId("request_id");
        });
  }
};

TEST_F(CreditCardAccessManagerOpaqueTokenTest, EmptyToken) {
  EXPECT_CALL(network_interface(), GetDataForAgent).Times(0);

  EXPECT_FALSE(RetrieveCard("").has_value());
}

TEST_F(CreditCardAccessManagerOpaqueTokenTest, ReturnsLocalCard) {
  payments::GetDataForAgentResponseDetails response_details;
  response_details.card_number = "4111111111111111";
  response_details.cvc = "123";
  response_details.expiration_month = 12;
  response_details.expiration_year = 2030;
  ExpectRequestAndRespond("opaque_token_xyz", PaymentsRpcResult::kSuccess,
                          response_details);

  std::optional<CreditCard> card = RetrieveCard("opaque_token_xyz");
  ASSERT_TRUE(card.has_value());
  EXPECT_EQ(card->record_type(), CreditCard::RecordType::kLocalCard);
  EXPECT_EQ(card->number(), u"4111111111111111");
  EXPECT_EQ(card->cvc(), u"123");
  EXPECT_EQ(card->expiration_month(), 12);
  EXPECT_EQ(card->expiration_year(), 2030);
}

// A failed request is not retried because the token is single use.
TEST_F(CreditCardAccessManagerOpaqueTokenTest, RequestFailed) {
  ExpectRequestAndRespond("opaque_token_xyz",
                          PaymentsRpcResult::kPermanentFailure,
                          payments::GetDataForAgentResponseDetails());

  EXPECT_FALSE(RetrieveCard("opaque_token_xyz").has_value());
}

}  // namespace autofill
