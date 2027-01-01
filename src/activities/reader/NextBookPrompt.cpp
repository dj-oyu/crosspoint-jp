#include "NextBookPrompt.h"

#include <I18n.h>
#include <Utf8.h>

#include <memory>
#include <utility>
#include <variant>

#include "BookFileHelper.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/util/ConfirmationActivity.h"

bool offerNextBook(Activity& reader, GfxRenderer& renderer, MappedInputManager& mappedInput,
                   const std::string& currentPath, std::function<void()> onDecline) {
  std::string nextPath = BookFileHelper::findNextInFolder(currentPath);
  if (nextPath.empty()) return false;

  std::string name = nextPath.substr(nextPath.rfind('/') + 1);
  utf8NfcNormalizeKana(name);
  reader.startActivityForResult(
      std::make_unique<ConfirmationActivity>(renderer, mappedInput, name, tr(STR_NEXT_BOOK_PROMPT), tr(STR_NO),
                                             tr(STR_OPEN), tr(STR_BACK)),
      [nextPath = std::move(nextPath), onDecline = std::move(onDecline)](const ActivityResult& result) {
        if (!result.isCancelled) {
          activityManager.goToReader(nextPath);
          return;
        }
        const auto* menu = std::get_if<MenuResult>(&result.data);
        if (menu && menu->action == ConfirmationActivity::RESULT_NEVER) onDecline();
      });
  return true;
}
