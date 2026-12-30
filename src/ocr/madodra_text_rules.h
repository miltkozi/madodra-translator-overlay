#pragma once
#include <string_view>

namespace md::textRules {
using View=std::wstring_view;
struct Correction { View from,to; };

// Order matters for overlapping accelerators and OCR substitutions.
inline constexpr View accelerators[]{L"BSIESC M",L"BSIESC",L"BS ESC",L"Enter",L"Tab",L"QE",L"T",L"M",L"*",L"9"};
inline constexpr Correction prompts[]{{L"タップて次へ",L"タップして次へ"},{L"盛リ",L"盛り"}};
inline constexpr View skipAccelerator=L"9スキップ";
inline constexpr View nonDialogue[]{L"次へ",L"閉じる"};
inline constexpr View floorPrefix=L"第", floorSuffix=L"階層", digits=L"0123456789０１２３４５６７８９";
constexpr bool floorText(View text){
    if(text.starts_with(floorPrefix))text.remove_prefix(floorPrefix.size());
    if(!text.ends_with(floorSuffix))return false;
    text.remove_suffix(floorSuffix.size());
    return !text.empty() && text.find_first_not_of(digits)==text.npos;
}
inline constexpr View bookTitle=L"もう何も恐くない", memoryTitle=L"記憶の光";
inline constexpr View books[]{bookTitle,L"記憶の光（",L"記憶の光("};
inline constexpr View rewardTitles[]{bookTitle,L"戦う使命を課された者たち",L"ふたりきりの病室で"};
inline constexpr View memoryItems[]{L"戦う使命",bookTitle,rewardTitles[2]};
inline constexpr View pickupItems[]{L"A-Qチップ",L"エンハンスグロウ"};
inline constexpr wchar_t stone[]=L"マギカストーン", stoneCount[]=L"マギカストーン×";
inline constexpr View homeEntry=L"光の間";
inline constexpr View fadingNotice[]{L"解放",L"されました"};
inline constexpr View homeNotice[]{L"メインクエスト",L"個目",L"記憶の窓",L"解放"};
inline constexpr View legal[]{L"利用規約",L"特商法",L"資金決済法"};
inline constexpr View offers[]{L"時間限定",L"販売期間"};
inline constexpr View homeLinks[]{homeEntry,L"ユニオン",L"プレイヤーマッチ",L"パーティ",L"クエスト"};
inline constexpr View returnHeaders[]{L"メインクエスト",L"ミッション",L"スクラッチ",L"ガチャ",L"交換所"};

constexpr bool bookCaption(View text){
    for(auto prefix:books)if(text.starts_with(prefix))return true;
    return false;
}
constexpr bool containsAny(View text,const auto& fragments){
    for(auto fragment:fragments)if(text.contains(fragment))return true;
    return false;
}
constexpr bool matches(View text,const auto& labels){
    for(auto label:labels)if(text==label)return true;
    return false;
}


// Shared OCR and snapshot vocabulary. Keep full-width spaces and digits
// distinct from the ASCII-only fields on the quest and bonus screens.
inline constexpr View partyFragments[]{L"編成",L"パーテ",L"Party"};
inline constexpr View arrowNoise=L"らつうっコユりち", numberSigns=L"+-＋－−×", numberSuffixes=L"%％(（";
inline constexpr View stats[]{L"攻撃力",L"防御力",L"クリティカル率",L"クリティカルダメージ",L"スピード"};
constexpr bool partyPrefix(View prefix){return prefix.ends_with(L"Party") || prefix.ends_with(L"パーティ");}
constexpr bool bonusIcon(View s){return s.starts_with(L"回ボーナス") || s.starts_with(L"Eボーナス");}
constexpr wchar_t missingTail(View s){return s.ends_with(L"強化す")?L'る':s.ends_with(L"ナマエのセンタ")?L'ク':0;}
constexpr bool powerValue(View s){
    return s.starts_with(L"推奨") && s.find_first_of(L"0123456789")!=View::npos &&
           s.find_first_not_of(L" 　0123456789,～~",2)==View::npos;
}
constexpr bool pickupRate(View s){
    return s.starts_with(L"PU率") && s.size()>=5 && s.size()<=7 &&
               (s.ends_with(L'%') || s.ends_with(L'％')) &&
               s.find_first_not_of(L"0123456789",3)==s.size()-1;
}
constexpr bool remainingCount(View text){
    if(!text.starts_with(L"残り") || !text.ends_with(L'回'))return false;
    auto number=text.substr(2,text.size()-3);
    return number.find_first_of(digits)!=number.npos &&
           number.find_first_not_of(L" 　0123456789０１２３４５６７８９")==number.npos;
}
constexpr bool standalone(View s){
    return s==memoryTitle || bookCaption(s) ||
           remainingCount(s) || s==L"必殺技" || s.ends_with(L"付与") ||
           s.starts_with(L"条件パーティ") || s==L"スキップ" || s==L"ボーナス一覧" ||
           s==L"挑戦" || s==L"1回引く" || s==L"10回引く" || s.contains(L"確定") ||
           s==L"SPが足りません" || s==L"通常攻撃" ||
           s.ends_with(L"獲得まで") || (s.starts_with(L"あと") && (s.ends_with(L"時間") || s.ends_with(L"日") || s.ends_with(L"周")));
}

inline constexpr std::wstring_view speakerSpaces=L" \t\r\n　\u00a0\u202f";
constexpr bool legacySpeaker(View source,View key){
    // Legacy model spellings observed on the two event nameplates.
    return (source==L"凪星そらな" && key==L"굴성지나") ||
           (source==L"エリュー・アリアドネ・ミクニ" && key.ends_with(L"아리아드네미쿠니"));
}

inline constexpr wchar_t exchange[]=L"交換所";
inline constexpr wchar_t bulkExchange[]=L"まとめて交換";
inline constexpr wchar_t enemyInfo[]=L"敵情報";
inline constexpr wchar_t collection[]=L"受取";
inline constexpr wchar_t party[]=L"パーティ";
inline constexpr wchar_t partyKo[]=L"파티";
inline constexpr wchar_t formation[]=L"編成";
inline constexpr wchar_t challenge[]=L"挑戦";
inline constexpr wchar_t recommended[]=L"推奨";
inline constexpr wchar_t attribute[]=L"推奨属性";
inline constexpr wchar_t condition[]=L"条件";
inline constexpr wchar_t partyCondition[]=L"条件パーティ";
inline constexpr wchar_t questRank[]=L"クエストRank";
inline constexpr wchar_t mainQuest[]=L"メインクエスト";
inline constexpr wchar_t drops[]=L"ドロップ報酬";
inline constexpr wchar_t firstReward[]=L"初回報酬";
inline constexpr wchar_t masterPower[]=L"マスター最高戦力";
inline constexpr wchar_t unionPower[]=L"ユニオン総戦力";
inline constexpr wchar_t unionSearch[]=L"ユニオンを探す";
inline constexpr wchar_t raid[]=L"リンクレイド";
inline constexpr wchar_t raidEvent[]=L"討伐祭";
inline constexpr wchar_t achievement[]=L"達成率";
inline constexpr wchar_t achievementNoise[]=L"逢成率";
inline constexpr wchar_t remaining[]=L"あと";
inline constexpr wchar_t acquired[]=L"入手順";
inline constexpr wchar_t mission[]=L"ミッション";
inline constexpr wchar_t chapterPrefix[]=L"3章スタ";
inline constexpr wchar_t chapterStart[]=L"3章スタート";
inline constexpr wchar_t memory[]=L"キオク";
inline constexpr wchar_t memorySuffix[]=L"のキオク";
inline constexpr wchar_t featureHead[]=L"フィー";
inline constexpr wchar_t shortFeatureHead[]=L"フィ";
inline constexpr wchar_t featureTail[]=L"チャーガチャ";
inline constexpr wchar_t bonusTail[]=L"スガチャは封入する";
inline constexpr wchar_t bonusPrefix[]=L"ボーナ";
inline constexpr wchar_t bonus[]=L"ボーナス";
inline constexpr wchar_t softTail[]=L"優し";
inline constexpr wchar_t attackOverlap[]=L"ま攻撃力";
inline constexpr wchar_t duty[]=L"戦う使命";
inline constexpr wchar_t level[]=L"Lv.";
inline constexpr wchar_t up[]=L"UP";
inline constexpr wchar_t down[]=L"DOWN";
inline constexpr wchar_t partyNumberKo[]=L"파티 ";
inline constexpr wchar_t attributeKo[]=L"추천 속성";
inline constexpr wchar_t pickupKo[]=L"픽업 ";

inline constexpr Correction honorifics[]{
    {L"凪星寸ん",L"凪星さん"},{L"凪星丈ん",L"凪星さん"}
};

inline constexpr Correction common[]{
    {L"名ブけて…",L"名づけて…"},{L"ロブけ",L"口づけ"},{L"ロづけ",L"口づけ"},
    {L"～っ！？",L"〜っ!?"},{L"～っ!？",L"〜っ!?"},{L"～っ!?",L"〜っ!?"},{L"～っ！?",L"〜っ!?"},
    {L"シーカーß",L"シーカーβ"},{L"無慈悲1に",L"無慈悲に"},
    {L"それが起まるのなら",L"それが起きるのなら"},{L"新しくでき方、",L"新しくできた、"},
    {L"魚方ちが",L"魚たちが"},{L"面の皮の厚すを",L"面の皮の厚さを"},
    {L"願Ｕの形を知っ方",L"願いの形を知った"},{L"素敵な人になれた５",L"素敵な人になれたら"},
    {L"取り柄もなしし",L"取り柄もないし"},{L"まとか\nマミさん",L"まどか\nマミさん"},
    {L"マミすん",L"マミさん"},{L"魔法少女が生する世界",L"魔法少女が生きる世界"},
    {L"だかラマミさん",L"だからマミさん"},{L"しちゃしそう",L"しちゃいそう"},
    {L"どんくすいし",L"どんくさいし"},{L"生みだす大寺な喜び",L"生みだす大きな喜び"},
    {L"マミマん",L"マミさん"},{L"はっきりすせて",L"はっきりさせて"},
    {L"美樹すやか",L"美樹さやか"},{L"ここですやかと",L"ここでさやかと"},
    {L"すやかちゃん",L"さやかちゃん"},{L"すやかさん",L"さやかさん"}
};

inline constexpr Correction words[]{
    {L"通常攻事",L"通常攻撃"},
    {L"エハンスグロウ",L"エンハンスグロウ"},
    {L"防御カアップ",L"防御力アップ"},{L"防御カダウン",L"防御力ダウン"},
    {L"タワイ開催中",L"タワー開催中"},
    {L"クェストRankは",L"クエストRankは"},{L"クェエストRankは",L"クエストRankは"},
    {L"覚えてまたのかな？",L"覚えてきたのかな？"},
    {L"ガ\"チャ",L"ガチャ"},{L"攻擊力",L"攻撃力"},
    {L"攻撃カアップ",L"攻撃力アップ"},{L"効果アップ°",L"効果アップ"},
    {L"%の確率",L"％の確率"},
    {L"プレイャーLv.",L"プレイヤーLv."},{L"マギカ」Man",L"マギカ」Main"},
    {L"単体攻擊",L"単体攻撃"},{L"全体攻擊",L"全体攻撃"},{L"通常攻擊",L"通常攻撃"},
    {L"ダ\"メージ",L"ダメージ"},{L"メインクェスト",L"メインクエスト"},
    {L"画面をタッ・プして次へ",L"画面をタップして次へ"},{L"推獎",L"推奨"}
};

inline constexpr Correction exactLabels[]{
    {L"プリズムオープ",L"プリズムオーブ"},{L"ディリー",L"デイリー"},
    {L"無料ガチ",L"無料ガチャ"},{L"プレイヤーマッ",L"プレイヤーマッチ"},
    {L"キラ盛りビ下ム",L"キラ盛りビーム"},{L"キラ盛りビトム",L"キラ盛りビーム"},
    {L"タップレて次へ",L"タップして次へ"},
    {L"10Ptとに継続！",L"10ptごとに継続！"},{L"次ヘ",L"次へ"},
    {L"ィベントの切替",L"イベントの切替"},{L"ィべントの切替",L"イベントの切替"},
    {L"ストーリーイベントi",L"ストーリーイベント"},
    {L"ジストーリーイベント",L"ストーリーイベント"},{L"ボーナスー覧",L"ボーナス一覧"},
    {L"防御カ",L"防御力"},{L"ショッフ。",L"ショップ"},
    {L"ャンセル",L"キャンセル"},{L"瓜殺技",L"必殺技"},{L"キル切替",L"スキル切替"},
    {L"ćパーテ",L"パーティ"},{L"ćパーティ",L"パーティ"},{L"ムパーテ",L"パーティ"},
    {L"パーテ",L"パーティ"},{L"ーティ",L"パーティ"},
    {L"タワ",L"タワー"},{L"がチャ",L"ガチャ"},{L"マギアガチ",L"マギアガチャ"},
    {L"わか５ない…",L"わからない…"},
    {L"ヘルプ°",L"ヘルプ"},{L"わか与ない…",L"わからない…"},{L"わか与ない",L"わからない"},
    {L"バフノデバフ",L"バフ / デバフ"},
    {L"AreaBossポイントにフいて",L"AreaBossポイントについて"},
    {L"ヒ戦",L"挑戦"},{L"ーゲット変更",L"ターゲット変更"},{L"ッション",L"ミッション"}
};

inline constexpr Correction shared[]{
    {L"中て逢",L"中で逢"},{L"..…",L"…"},{L"・・・",L"…"},
    {L"~フ!",L"〜っ!"},{L"ラ~ん",L"う〜ん"},{L"に硤",L"には"},
    {L"そラ",L"そう"},{L"茯ん",L"なん"},{L"んサY",L"だけど"},
    {L"! ?",L"!?"},{L"…•",L"… "},{L"的硤",L"的には"},
    {L"プわあ",L"うわぁ"},{L"よ刻フ",L"よかっ"},{L"っ方わ",L"ったわ"},
    {L"記檍",L"記憶"},{L"記億",L"記憶"},{L"み方い",L"みたい"},
    {L"たいんね",L"たいだね"},{L"まフて",L"まって"},{L"まフ方",L"まった"},
    {L"て守方",L"てきた"},{L"んいぶ",L"だいぶ"},{L"ん凵ぶ",L"だいぶ"},
};

inline constexpr Correction menu[]{
    {L"インビジプル",L"インビジブル"},{L"盛リ",L"盛り"},{L"ルべー",L"ルベー"},
    {L"、ツション",L"ミッション"},{L"、ンヨン",L"ション"},{L"ノヾーティ",L"パーティ"},
    {L"ごツション",L"ミッション"},{L".…..",L"…"},{L"/ヾーティ",L"パーティ"},
    {L"キャンべーン",L"キャンペーン"},{L"キャンペーン-",L"キャンペーン"},
    {L"お、ノレプ",L"ヘルプ"},{L"、ンヨップ",L"ショップ"},{L"プロフィ-ノレ",L"プロフィール"},
    {L"0ホーム",L"ホーム"},{L"プレイクゲージ",L"ブレイクゲージ"},{L"確率て",L"確率で"},
    {L"通リ",L"通り"},{L"タメージ",L"ダメージ"},
    {L"被タメ",L"被ダメ"},{L"ス十ル",L"スキル"},{L"アレイヤー",L"プレイヤー"},
    {L"後からても",L"後からでも"},{L"ソウル・サルペ",L"ソウル・サルベ"},{L"鉱夢",L"夢"},
    {L"自動て",L"自動で"},{L"タップて",L"タップで"},{L"となリ",L"となり"},
    {L"オートて",L"オートで"},{L"八トル",L"バトル"},{L"FU LL",L"FULL"},
    {L"SEMー",L"SEMI"},{L"てす。",L"です。"},
    {L"あリます",L"あります"},{L"になリ",L"になり"},
    {L"によリ",L"により"},{L"キャンセノレ",L"キャンセル"},{L"マギアポックス",L"マギアボックス"},
    {L"薔薇園の魔文",L"薔薇園の魔女"},{L"薔薇園の度女",L"薔薇園の魔女"},{L"鹿目まY・カ",L"鹿目まどか"},
    {L"ゆ記憶",L"の記憶"},{L"ディリー",L"デイリー"},{L"べージ",L"ページ"},
    {L"AーQ",L"A-Q"},{L"何刻言",L"何か言"},{L"言フ方",L"言った"},
};

inline constexpr View homeNoise[]{
    L"レイ",L"ヨッ",L"ョッフ",L"プレ",L"まどか人で力",L"まどか半力",L"まどがん半力",L"迎8",L"ガチ",
    L"ほどかマキカ",L"ほどかマギカ",L"まどかマキカ"
};
}
