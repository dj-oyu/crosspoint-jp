#pragma once

#include <functional>
#include <string>

class Activity;
class GfxRenderer;
class MappedInputManager;

// 読み終えたとき、同じフォルダにファイル名順で次の本があれば、開くかどうかを尋ねる。
// 「開く」で次の本へ、「いいえ」で onDecline、「戻る」で読んでいた画面に留まる。
// 次の本が無ければ何もせず false を返すので、呼び出し側が従来の読了処理を行う。
bool offerNextBook(Activity& reader, GfxRenderer& renderer, MappedInputManager& mappedInput,
                   const std::string& currentPath, std::function<void()> onDecline);
