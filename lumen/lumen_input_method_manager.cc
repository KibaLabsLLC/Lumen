#include "lumen/lumen_input_method_manager.h"

#include <algorithm>
#include <utility>

namespace kibaos {
namespace {

using ash::input_method::InputMethodDescriptor;
using ash::input_method::InputMethodDescriptors;
using ash::input_method::InputMethodManager;
using ash::input_method::InputMethodUtil;

class LumenInputMethodManagerState final
    : public InputMethodManager::State {
 public:
  LumenInputMethodManagerState()
      : fallback_(InputMethodUtil::GetFallbackInputMethodDescriptor()) {
    enabled_input_method_ids_.push_back(fallback_.id());
  }
  ~LumenInputMethodManagerState() override = default;

  scoped_refptr<InputMethodManager::State> Clone() const override {
    return new LumenInputMethodManagerState();
  }

  void AddInputMethodExtension(
      const std::string& extension_id,
      const InputMethodDescriptors& descriptors,
      ash::TextInputMethod* instance) override {}
  void RemoveInputMethodExtension(
      const std::string& extension_id) override {}
  void ChangeInputMethod(const std::string& input_method_id,
                         bool show_message) override {}
  void ChangeInputMethodToJpKeyboard() override {}
  void ChangeInputMethodToJpIme() override {}
  void ToggleInputMethodForJpIme() override {}
  bool EnableInputMethod(
      const std::string& new_enabled_input_method_id) override {
    if (new_enabled_input_method_id.empty()) {
      return false;
    }
    if (std::find(enabled_input_method_ids_.begin(),
                  enabled_input_method_ids_.end(),
                  new_enabled_input_method_id) ==
        enabled_input_method_ids_.end()) {
      enabled_input_method_ids_.push_back(new_enabled_input_method_id);
    }
    return true;
  }
  void EnableLoginLayouts(
      const base::i18n::LanguageTag& language_code,
      const std::vector<std::string>& initial_layouts) override {}
  void EnableOobeInputMethods(
      const base::i18n::LanguageTag& language_code,
      const std::vector<std::string>& initial_input_methods) override {}
  void DisableNonLockScreenLayouts() override {}
  void GetInputMethodExtensions(InputMethodDescriptors* result) override {
    if (result) {
      result->clear();
    }
  }
  InputMethodDescriptors
  GetEnabledInputMethodsSortedByLocalizedDisplayNames() const override {
    return InputMethodDescriptors{fallback_};
  }
  InputMethodDescriptors GetEnabledInputMethods() const override {
    return InputMethodDescriptors{fallback_};
  }
  const std::vector<std::string>& GetEnabledInputMethodIds() const override {
    return enabled_input_method_ids_;
  }
  const InputMethodDescriptor* GetInputMethodFromId(
      const std::string& input_method_id) const override {
    return input_method_id == fallback_.id() ? &fallback_ : nullptr;
  }
  size_t GetNumEnabledInputMethods() const override {
    return enabled_input_method_ids_.size();
  }
  void SetEnabledExtensionImes(
      base::span<const std::string> ids) override {}
  void SetInputMethodLoginDefault(bool is_in_oobe_context) override {}
  void SetInputMethodLoginDefaultFromVPD(
      const std::string& locale,
      const std::string& layout) override {}
  void SwitchToNextInputMethod() override {}
  void SwitchToLastUsedInputMethod() override {}
  InputMethodDescriptor GetCurrentInputMethod() const override {
    return fallback_;
  }
  bool ReplaceEnabledInputMethods(
      const std::vector<std::string>& new_enabled_input_method_ids) override {
    if (new_enabled_input_method_ids.empty()) {
      return false;
    }
    enabled_input_method_ids_ = new_enabled_input_method_ids;
    return true;
  }
  bool SetAllowedInputMethods(
      const std::vector<std::string>& allowed_input_method_ids) override {
    allowed_input_method_ids_ = allowed_input_method_ids;
    return true;
  }
  const std::vector<std::string>& GetAllowedInputMethodIds() const override {
    return allowed_input_method_ids_;
  }
  std::string GetAllowedFallBackKeyboardLayout() const override {
    return fallback_.id();
  }
  void EnableInputView() override {}
  void DisableInputView() override {}
  const GURL& GetInputViewUrl() const override { return input_view_url_; }
  InputMethodManager::UIStyle GetUIStyle() const override { return ui_style_; }
  void SetUIStyle(InputMethodManager::UIStyle ui_style) override {
    ui_style_ = ui_style;
  }

 private:
  InputMethodDescriptor fallback_;
  std::vector<std::string> enabled_input_method_ids_;
  std::vector<std::string> allowed_input_method_ids_;
  GURL input_view_url_;
  InputMethodManager::UIStyle ui_style_ = InputMethodManager::UIStyle::kNormal;
};

}  // namespace

LumenInputMethodManager::LumenInputMethodManager()
    : state_(new LumenInputMethodManagerState()), util_(&delegate_) {}

LumenInputMethodManager::~LumenInputMethodManager() = default;

void LumenInputMethodManager::AddObserver(Observer* observer) {}
void LumenInputMethodManager::AddCandidateWindowObserver(
    CandidateWindowObserver* observer) {}
void LumenInputMethodManager::AddImeMenuObserver(ImeMenuObserver* observer) {}
void LumenInputMethodManager::RemoveObserver(Observer* observer) {}
void LumenInputMethodManager::RemoveCandidateWindowObserver(
    CandidateWindowObserver* observer) {}
void LumenInputMethodManager::RemoveImeMenuObserver(
    ImeMenuObserver* observer) {}
void LumenInputMethodManager::ActivateInputMethodMenuItem(
    const std::string& key) {}
void LumenInputMethodManager::ConnectInputEngineManager(
    mojo::PendingReceiver<ash::ime::mojom::InputEngineManager> receiver) {}
void LumenInputMethodManager::BindInputMethodUserDataService(
    mojo::PendingReceiver<ash::ime::mojom::InputMethodUserDataService> receiver) {}
bool LumenInputMethodManager::IsISOLevel5ShiftUsedByCurrentInputMethod() const {
  return false;
}
bool LumenInputMethodManager::IsAltGrUsedByCurrentInputMethod() const {
  return false;
}
bool LumenInputMethodManager::ArePositionalShortcutsUsedByCurrentInputMethod()
    const {
  return true;
}
ash::input_method::ImeKeyboard* LumenInputMethodManager::GetImeKeyboard() {
  return &keyboard_;
}
ash::input_method::InputMethodUtil*
LumenInputMethodManager::GetInputMethodUtil() {
  return &util_;
}
ash::ComponentExtensionIMEManager*
LumenInputMethodManager::GetComponentExtensionIMEManager() {
  return nullptr;
}
bool LumenInputMethodManager::IsLoginKeyboard(const std::string& layout) const {
  return true;
}
std::string LumenInputMethodManager::GetMigratedInputMethodID(
    const std::string& input_method_id) {
  return input_method_id;
}
bool LumenInputMethodManager::GetMigratedInputMethodIDs(
    std::vector<std::string>* input_method_ids) {
  return false;
}
scoped_refptr<InputMethodManager::State>
LumenInputMethodManager::CreateNewState(Profile* profile) {
  return new LumenInputMethodManagerState();
}
scoped_refptr<InputMethodManager::State>
LumenInputMethodManager::GetActiveIMEState() {
  return state_;
}
void LumenInputMethodManager::SetState(
    scoped_refptr<InputMethodManager::State> state) {
  if (state) {
    state_ = std::move(state);
  } else {
    state_ = new LumenInputMethodManagerState();
  }
}
void LumenInputMethodManager::ImeMenuActivationChanged(bool is_active) {}
void LumenInputMethodManager::NotifyImeMenuItemsChanged(
    const std::string& engine_id,
    const std::vector<MenuItem>& items) {}
void LumenInputMethodManager::MaybeNotifyImeMenuActivationChanged() {}
void LumenInputMethodManager::OverrideKeyboardKeyset(
    ash::input_method::ImeKeyset keyset) {}
void LumenInputMethodManager::SetImeMenuFeatureEnabled(
    ImeMenuFeature feature,
    bool enabled) {
  if (enabled) {
    features_enabled_state_ |= static_cast<uint32_t>(feature);
  } else {
    features_enabled_state_ &= ~static_cast<uint32_t>(feature);
  }
}
bool LumenInputMethodManager::GetImeMenuFeatureEnabled(
    ImeMenuFeature feature) const {
  return (features_enabled_state_ & static_cast<uint32_t>(feature)) != 0;
}
void LumenInputMethodManager::NotifyObserversImeExtraInputStateChange() {}
void LumenInputMethodManager::NotifyInputMethodExtensionAdded(
    const std::string& extension_id) {}
void LumenInputMethodManager::NotifyInputMethodExtensionRemoved(
    const std::string& extension_id) {}

}  // namespace kibaos
