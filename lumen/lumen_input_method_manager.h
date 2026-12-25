#ifndef LUMEN_LUMEN_INPUT_METHOD_MANAGER_H_
#define LUMEN_LUMEN_INPUT_METHOD_MANAGER_H_

#include <cstdint>
#include <string>
#include <vector>

#include "base/containers/span.h"
#include "base/memory/scoped_refptr.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "ui/base/ime/ash/fake_ime_keyboard.h"
#include "ui/base/ime/ash/fake_input_method_delegate.h"
#include "ui/base/ime/ash/input_method_manager.h"
#include "ui/base/ime/ash/input_method_util.h"

namespace kibaos {

class LumenInputMethodManager
    : public ash::input_method::InputMethodManager {
 public:
  LumenInputMethodManager();
  ~LumenInputMethodManager() override;

  void AddObserver(Observer* observer) override;
  void AddCandidateWindowObserver(
      CandidateWindowObserver* observer) override;
  void AddImeMenuObserver(ImeMenuObserver* observer) override;
  void RemoveObserver(Observer* observer) override;
  void RemoveCandidateWindowObserver(
      CandidateWindowObserver* observer) override;
  void RemoveImeMenuObserver(ImeMenuObserver* observer) override;
  void ActivateInputMethodMenuItem(const std::string& key) override;
  void ConnectInputEngineManager(
      mojo::PendingReceiver<ash::ime::mojom::InputEngineManager> receiver)
      override;
  void BindInputMethodUserDataService(
      mojo::PendingReceiver<ash::ime::mojom::InputMethodUserDataService>
          receiver)
      override;
  bool IsISOLevel5ShiftUsedByCurrentInputMethod() const override;
  bool IsAltGrUsedByCurrentInputMethod() const override;
  bool ArePositionalShortcutsUsedByCurrentInputMethod() const override;
  ash::input_method::ImeKeyboard* GetImeKeyboard() override;
  ash::input_method::InputMethodUtil* GetInputMethodUtil() override;
  ash::ComponentExtensionIMEManager* GetComponentExtensionIMEManager() override;
  bool IsLoginKeyboard(const std::string& layout) const override;
  std::string GetMigratedInputMethodID(
      const std::string& input_method_id) override;
  bool GetMigratedInputMethodIDs(
      std::vector<std::string>* input_method_ids) override;
  scoped_refptr<State> CreateNewState(Profile* profile) override;
  scoped_refptr<InputMethodManager::State> GetActiveIMEState() override;
  void SetState(scoped_refptr<InputMethodManager::State> state) override;
  void ImeMenuActivationChanged(bool is_active) override;
  void NotifyImeMenuItemsChanged(
      const std::string& engine_id,
      const std::vector<MenuItem>& items) override;
  void MaybeNotifyImeMenuActivationChanged() override;
  void OverrideKeyboardKeyset(ash::input_method::ImeKeyset keyset) override;
  void SetImeMenuFeatureEnabled(ImeMenuFeature feature,
                                bool enabled) override;
  bool GetImeMenuFeatureEnabled(ImeMenuFeature feature) const override;
  void NotifyObserversImeExtraInputStateChange() override;
  void NotifyInputMethodExtensionAdded(
      const std::string& extension_id) override;
  void NotifyInputMethodExtensionRemoved(
      const std::string& extension_id) override;

 private:
  scoped_refptr<InputMethodManager::State> state_;
  ash::input_method::FakeInputMethodDelegate delegate_;
  ash::input_method::FakeImeKeyboard keyboard_;
  ash::input_method::InputMethodUtil util_;
  uint32_t features_enabled_state_ = 0;
};

}  // namespace kibaos

#endif  // LUMEN_LUMEN_INPUT_METHOD_MANAGER_H_
