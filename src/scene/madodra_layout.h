#pragma once
#include "geometry.h"

namespace md {
// Normalized viewport regions and per-mille boundaries.
inline constexpr double cinemaShift = .061, cinemaSampleY = .911;
inline constexpr Roi narrationBand{.14,.26,.72,.48};
inline constexpr Roi movieBand{.14,.75,.72,.15};
inline constexpr Roi letterboxBand{.04,.87,.92,.11};
inline constexpr Roi pickupBand{.044,.103,.238,.224};
inline constexpr Roi pathBubble{.33,.632,.405,.086};
inline constexpr Roi stoneBand{0,.088,.28,.10};
inline constexpr Roi bannerHeading{.59,.145,.27,.105};
inline constexpr Roi bannerBody{.55,.26,.35,.155};
inline constexpr Roi bannerCards{.40,.835,.38,.08};
inline constexpr int guideStart = 935, dialogueLimit = 938, guideInkTop = 951, guideInkEnd = 993; // per mille
inline constexpr std::array<Roi, 2> skillAreas{{{.28, .12, .44, .12}, {.60, .78, .38, .14}}};

namespace hud {
// Fixed 3840 x 2160 edges use the same rounding as dynamic hudBox crops.
consteval Roi box(int x,int y,int right,int bottom){
    if(x<0 || y<0 || x>=right || y>=bottom || right>3840 || bottom>2160)throw "Invalid HUD box";
    return {x/3840.,y/2160.,(right-x)/3840.,(bottom-y)/2160.};
}
inline constexpr Roi actionBanner=box(2900,1240,3800,1540);
inline constexpr Roi pathInk=box(1300,1416,2790,1510);
inline constexpr Roi moviePlay=box(2950,2060,3320,2135);
inline constexpr Roi movieSkip=box(3570,2060,3810,2135);
inline constexpr Roi nextGuide=box(3196,2054,3318,2134);
inline constexpr Roi skipGuide=box(3574,2054,3810,2134);

inline constexpr Roi fadingHome=box(980,975,1650,1160);
inline constexpr Roi notice=box(634,869,3206,1231);
inline constexpr Roi limitPanel=box(537,330,3303,2017);
inline constexpr Roi playerPanel=box(537,308,3303,2017);
inline constexpr Roi tallStats=box(537,200,3303,2110);
inline constexpr Roi shortStats=box(537,460,3303,2110);
inline constexpr Roi resultPanel=box(850,540,2995,2040);

inline constexpr Roi navigation=box(80,1860,3780,2040);
inline constexpr Roi shopOffer=box(900,540,3140,1200);
inline constexpr Roi exchangeTitle=box(1500,220,3800,435);
inline constexpr Roi exchangeDialog=box(1650,185,2180,360);
inline constexpr Roi exchangeStock=box(1600,560,3800,1850);
inline constexpr Roi skipHeading=box(1740,215,2110,310);
inline constexpr Roi skipBody=box(1370,910,2470,1120);
inline constexpr Roi exchangeHeading=box(1500,240,3800,420);
inline constexpr Roi exchangeGrid=box(1600,396,3840,1890);
inline constexpr Roi modalContent=box(2120,305,3590,1690);
inline constexpr Roi bannerContent=box(2170,580,3400,745);
inline constexpr Roi partyWatch=box(2750,1840,2970,1990);

inline constexpr Roi attackLabel=box(3010,1810,3310,1990);
inline constexpr Roi skillLabel=box(3380,1610,3760,1800);
inline constexpr Roi statLeft=box(1550,878,1856,1004);
inline constexpr Roi statRight=box(1984,878,2290,1004);
inline constexpr Roi attackStat=box(2130,1080,2376,1170);
inline constexpr Roi defenseStat=box(730,1246,974,1336);
inline constexpr Roi rewardTitle=box(1100,360,2740,652);
inline constexpr Roi resultStats=box(830,1200,1720,1640);
inline constexpr Roi limitTitle=box(1520,360,2310,652);
inline constexpr Roi limitStats=box(860,1290,1560,1610);
inline constexpr Roi singlePath=box(1190,860,1900,980);
inline constexpr Roi singlePower=box(1990,877,3020,995);
inline constexpr Roi pairedPaths=box(3070,690,3800,1000);
inline constexpr Roi pathDetails=box(1350,1650,2510,2050);
inline constexpr Roi formationAttribute=box(440,560,720,1260);
inline constexpr Roi targetCancel=box(3080,1800,3830,1980);
inline constexpr Roi homeFooter=box(0,1900,3840,2017);

inline constexpr Roi bookEpisode=box(1060,732,2120,864);
inline constexpr Roi formationLeft=box(2260,1050,2890,1152);
inline constexpr Roi formationRight=box(2890,1070,3212,1165);
inline constexpr Roi barrierSearch=box(80,1080,2900,1780);
inline constexpr Roi battleIcons=box(245,1970,2550,2050);
inline constexpr Roi barrierSkill=box(3480,1240,3710,1350);
inline constexpr Roi barrierRows=box(500,1080,2800,1780);
inline constexpr Roi challengeTab=box(192,850,590,997);

inline constexpr Roi rankHeading=box(750,460,3100,1000);
inline constexpr Roi rankBody=box(500,1030,3400,1470);
inline constexpr Roi partyTile=box(2780,1894,3168,2020);
inline constexpr Roi barrierLabel=box(3460,1240,3720,1360);
inline constexpr Roi iconColumn=box(422,215,570,2035);
inline constexpr Roi titleBadge=box(1280,936,2560,1004);
inline constexpr Roi formationMenu=box(2000,200,3700,1510);

inline constexpr Roi leftIcon=box(100,1410,800,1510);
inline constexpr Roi footerIcons=box(0,1920,3840,2034);
inline constexpr Roi returnDivider=box(201,60,241,140);
inline constexpr Roi returnArm=box(100,120,167,144);
inline constexpr Roi statIconLeft=box(302,918,1100,1320);
inline constexpr Roi statIconRight=box(2360,1460,2870,1780);
inline constexpr Roi questCards=box(950,1660,2980,1850);
inline constexpr Roi questHeader=box(0,0,1100,210);
inline constexpr Roi questLeft=box(1160,1660,1480,1850);
inline constexpr Roi questRight=box(2360,1660,2680,1850);
inline constexpr Roi recommendedPower=box(1880,850,3550,1000);
inline constexpr Roi partyLabel=box(1880,1050,3550,1210);
inline constexpr Roi questCondition=box(1800,1660,3840,1790);
inline constexpr Roi questDivider=box(2700,903,3280,978);
inline constexpr Roi questLabels=box(1880,850,3550,1280);
inline constexpr Roi chapter=box(160,1040,740,1260);
inline constexpr Roi chapterTop=box(248,1070,581,1138);
inline constexpr Roi chapterBottom=box(248,1166,581,1234);

inline constexpr Roi skillText=box(3499,1272,3680,1344);
inline constexpr Roi homeSpeech=box(2640,523,3350,873);
inline constexpr Roi homeLogo=box(2880,455,3560,686);
inline constexpr Roi snsLogo=box(130,250,960,450);
inline constexpr Roi snsLink=box(130,440,960,580);
inline constexpr Roi homeNotice=box(620,858,3210,1230);
inline constexpr Roi homeButton=box(3190,1400,3540,1550);
inline constexpr Roi homeButtonText=box(3242,1448,3480,1508);
inline constexpr Roi chapterPromo=box(2770,670,3600,890);
inline constexpr Roi chapterLink=box(2990,710,3440,810);
inline constexpr Roi chapterLinkText=box(3020,724,3368,797);
inline constexpr Roi counter=box(0,0,966,182);
inline constexpr Roi resultColumn=box(852,562,2880,1210);
inline constexpr Roi battleSkill=box(3340,1540,3820,1850);

inline constexpr Roi aqSpeaker=box(1840,1484,2000,1560);
inline constexpr Roi skipButton=box(1800,1750,3840,1920);

// Relative recognition and rendering bands.
inline constexpr Roi floorBand{.422,.85,.156,.08};
inline constexpr Roi bannerText{.59,.15,.34,.63};
inline constexpr Roi subtitlePill{.12,.872,.76,.062};
inline constexpr Roi modalPanel{.13,.08,.74,.82};
inline constexpr Roi translucentResult{.20,.06,.60,.89};
inline constexpr Roi defeat{.105,.07,.79,.85};
inline constexpr Roi rightHeading{.611,.148,.258,.113};
inline constexpr Roi leftHeading{.133,.148,.144,.113};
inline constexpr Roi partyHeading{.708,.15,.156,.105};
inline constexpr Roi battleStage{0,.24,1.,.54};
inline constexpr Roi battleNoise{.12,.25,.57,.46};
inline constexpr Roi sideLogo{.02,.35,.21,.15};
inline constexpr Roi centerLogo{.24,.18,.52,.28};
inline constexpr Roi ornament{.43,.47,.14,.14};
inline constexpr Roi carousel{0.,.18,1.,.28};
inline constexpr Roi tabLeft{.112,.15,.16,.105};
inline constexpr Roi tabRight{.708,.15,.16,.105};
inline constexpr Roi leftPower{.39,.40,.16,.07};
inline constexpr Roi rightPower{.63,.50,.17,.07};
inline constexpr Roi formationButton{.86,.48,.12,.09};
inline constexpr Roi challengeButton{.75,.79,.22,.10};
inline constexpr Roi missionTab{.02,.11,.16,.09};
inline constexpr Roi questPower{.71,.407,.13,.068};
inline constexpr Roi leftAnchor{.123,.507,.033,.039};
inline constexpr Roi rightAnchor{.939,.519,.040,.034};
inline constexpr Roi partyIconLeft{.508,.421,.032,.030};
inline constexpr Roi partyIconRight{.753,.518,.032,.032};
inline constexpr Roi modalInterior{.08,.08,.84,.84};
inline constexpr Roi enemyPanel{.55,.09,.43,.84};
inline constexpr Roi panelControls{.48,.54,.51,.24};
inline constexpr Roi dialogueCrop{.295,.661333,.410,.220445};
inline constexpr Roi logoCrop{.28,.22,.44,.23};
inline constexpr Roi latinCrop{.305,.315,.105,.095};
inline constexpr Roi shopCrop{.445,.885,.11,.06};
inline constexpr Roi dailyCrop{.048,.131,.096,.069};
inline constexpr Roi partyCrop{.543,.502,.075,.059};
inline constexpr Roi topRightCrop{.68,.125,.20,.142};
inline constexpr Roi mobileName{.1,.51,.8,.06};
inline constexpr Roi mobileDialogue{.06,.57,.88,.14};


// Menu artwork uses the UHD grid. Keep integer division on party labels
// and the asymmetric edge rounding on the scrolling banner rail.
inline constexpr int partyLeft=468,partyRight=714;
inline constexpr int bonusLeft=240,bonusColumns[]{608,1544,2480,3416},bonusTolerance=115;
inline constexpr Point returnHollow{145,98};
inline constexpr int returnRule=228,returnPadding=21,arrowEnd=192;
inline constexpr int statTextLeft=414,statTextRight=2474,statOverlap=2400;
inline constexpr int powerOffset=104,questRule=2726,conditionWidth=624,powerWidth=726;
inline constexpr int recommendationWidth=156,questLabelWidth=642,unionLabel=1604;
inline constexpr int bannerCenter=1395; // 1920 x 1080
inline constexpr int productTolerance=16;
inline int exchangeStart(Rect view){return view.x+view.w*2/5;}
inline bool partyLeftRow(int y,Rect v){return y>=v.y+v.h*.40 && y<v.y+v.h*.46;}
inline bool partyRightRow(int y,Rect v){return y>=v.y+v.h*.50 && y<v.y+v.h*.56;}
inline bool missionSidebar(Rect r,Rect v){
    return r.x<v.x+v.w*45/1000 && r.right()>v.x+v.w*8/100 &&
           r.y>=v.y+v.h*12/100 && r.bottom()<=v.y+v.h*86/100;
}
inline Rect bannerRail(Rect view){
    int left=int(view.w*.898),right=int(std::ceil(view.w*.901));
    int top=scaledInt(view.h,271,1000),bottom=scaledInt(view.h,345,1000);
    return {view.x+left,view.y+top,right-left,bottom-top};
}
inline constexpr int hoverCols=6,hoverRows=4;
inline Rect hoverCell(Rect view){
    return {view.x+view.w*2/100,view.y+view.h*10/100,view.w*96/(100*hoverCols),view.h*82/(100*hoverRows)};
}
inline constexpr Roi questRuleSearch=box(1758,850,1806,1210);
inline constexpr Roi rankPanel=box(1430,230,2420,455);
inline constexpr Roi upperRule=box(1758,886,1806,953);
inline constexpr Roi lowerRule=box(1758,1097,1806,1160);
inline constexpr Roi questParty=box(1490,850,2200,1210);
inline constexpr Roi carouselRewards=box(970,275,2850,1250);
inline constexpr Roi carouselStats=box(1080,740,2120,1210);
inline constexpr Roi unionCards=box(1150,420,3050,2010);
inline constexpr Roi raidCard=box(310,1440,1090,1960);
inline constexpr Roi raidRate=box(463,1550,659,1628);

// WinRT recovery crops.
namespace detail {
inline constexpr Roi fastForward{.718,.947,.055,.05};
inline constexpr Roi actionEffects{.36,.15,.28,.065};
inline constexpr Roi normalAttack{.775,.876,.093,.05};
inline constexpr Roi battleSkill{.893,.761,.067,.048};
inline constexpr Roi actionSummary{.775,.63,.165,.055};
inline constexpr Roi ultimate{.812,.84,.072,.054};
inline constexpr Roi compactAttack{.79,.84,.08,.058};
inline constexpr Roi statusEffects{.265,.376,.46,.1};
inline constexpr Roi ultimateTitle{.405,.58,.145,.074};
inline constexpr Roi gauge{.64,.174,.211,.06};
inline constexpr Roi menu{.30,.11,.075,.054};
inline constexpr Roi support{.30,.614,.09,.075};
inline constexpr Roi unionLink{.28,.879,.15,.054};
inline constexpr Roi party{.73,.879,.09,.054};
inline constexpr Roi rewards{.62,.22,.31,.11};
}

// Repeated UHD items and player keycaps.
inline constexpr int productColumns[]{1968,2706,3446}, productRows[]{596,1500};
inline constexpr int pickupY(int row){return 300+155*row;}
inline constexpr int playerKeys[]{2886,3386,3476}, otherKeys[]{3080,2280};
inline constexpr int rewardKey=1790;
inline constexpr int nextRim[]{3025,3168}, skipRim[]{3383,3443}, guideGap[]{3315,3368};
inline constexpr int mouseRim[]{3476,3508}, rimTop=2068, rimBottom=2123, mouseY=2104;

// Keycaps and controls are sampled on the 1920 x 1080 grid.
namespace key {
inline constexpr int top=1030, width=24, height=30;
inline constexpr int space=645, log=902, autoPlay=1137, fastForward=1360;
inline constexpr int tab=420, singleTab=727, target=650, details=957, enemy=1237;
inline constexpr int battle=1400, speed=1611, pause=1745;
inline constexpr int movieSkip=1300, moviePause=1540, movieMouse=1600;
inline constexpr int map=378, mapLeft=1340, mapRight=1420, mapUp=1720, mapDown=1800;
inline constexpr int footerLeft=1500, footerRight=1580, gacha=1080, quickMenu=1425;
inline constexpr int story[]{autoPlay,fastForward}, shortStory[]{1515,1765};
inline constexpr int home[]{395,650,842,1059,1687};
inline constexpr int corridor[]{842,1116,1358,speed,pause};
inline constexpr int commands[]{details,enemy,battle,speed};
inline constexpr int quest[]{100,160,403,700,875,910,1183,1730}, path[]{403,700,1183,1730};
}
inline constexpr Roi skillCard=box(1920,228,3816,1318);
inline constexpr Roi skillBody=box(1990,646,3738,1256);
inline constexpr int touchMargin=96, touchDrop=30, portraitPitch=216;
inline constexpr Point attackRing{1582,886}, skillRing{1778,798};
inline constexpr Point attackRule{1582,762}, skillRule{1777,675};

namespace captions {
// Caption bounds exclude keycaps, mouse glyphs and AUTO. Fixed commands
// need no OCR batch or network request, even during an ultimate movie.
struct Slot {
    int left,right;
    const wchar_t* ja;
    const wchar_t* ko;
    int top=2050,bottom=2146;
};
inline constexpr Slot movieControls[]{
    {2952,3318,L"一時停止/再生",L"일시 정지/재생"},{3575,3810,L"スキップ",L"건너뛰기"}
};
inline constexpr Slot story[]{
    {1472,1706,L"UI非表示",L"UI 숨기기"},{1974,2216,L"会話ログ",L"대화 기록"},
    {2780,2954,L"早送り",L"빨리 감기"},{3212,3456,L"スキップ",L"건너뛰기"},
    {3680,3808,L"次へ",L"다음"}
};
inline constexpr Slot home[]{
    {880,1238,L"プレイヤーLv.",L"플레이어 Lv."},{1390,1615,L"チャット",L"채팅"},
    {1771,2056,L"ミッション",L"미션"},{2203,2704,L"プレゼントボックス",L"선물함"},
    {2859,3306,L"クイックメニュー",L"퀵 메뉴"},{3576,3808,L"UI非表示",L"UI 숨기기"}
};
inline constexpr Slot cinema[]{
    {2766,3009,L"スキップ",L"건너뛰기"},{3572,3808,L"一時停止",L"일시 정지"}
};
inline constexpr Slot target[]{
    {1461,1860,L"ターゲット変更",L"타깃 변경"},{2120,2408,L"スキル詳細",L"스킬 상세"},
    {2554,2732,L"敵情報",L"적 정보"},{3301,3427,L"倍速",L"배속"},
    {3572,3808,L"一時停止",L"일시 정지"},{3545,3776,L"キャンセル",L"취소",1898,1954}
};
inline constexpr Slot corridor[]{
    {2036,2166,L"移動",L"이동"},{2310,2652,L"見つけたもの",L"발견한 것"},
    {3301,3427,L"倍速",L"배속"},{3572,3808,L"メニュー",L"메뉴"}
};
inline constexpr Slot battle[]{
    {3301,3427,L"倍速",L"배속"},{3572,3808,L"一時停止",L"일시 정지"}
};
inline constexpr Slot compactButtons[]{
    {3071,3256,L"通常攻撃",L"일반 공격",1841,1901},
    {3451,3653,L"戦闘スキル",L"전투 스킬",1661,1719}
};
inline constexpr Slot ultimate[]{{3120,3369,L"必殺技",L"필살기",1818,1914}};
inline constexpr Slot tabs[]{
    {957,1244,L"スキル切替",L"스킬 전환"},{1572,1859,L"スキル切替",L"스킬 전환"}
};
inline constexpr Slot homeTiles[]{
    {240,443,L"光の間",L"빛의 방",1915,1996},
    {638,1098,L"プレイヤーマッチ",L"플레이어 매치",1927,2009},
    {1270,1515,L"ユニオン",L"유니온",1927,2009},
    {1796,2042,L"ショップ",L"숍",1927,2009},
    {2346,2544,L"ガチャ",L"가챠",1927,2009},
    {2840,3088,L"パーティ",L"파티",1927,2009},
    {3370,3620,L"クエスト",L"퀘스트",1915,1996}
};
inline constexpr Slot paths[]{
    {1444,1882,L"分岐路へ向かう",L"분기점으로 이동",887,962},
    {3238,3640,L"分岐路へ向かう",L"분기점으로 이동",732,803},
    {3238,3640,L"ゴールへ向かう",L"골 지점으로 이동",882,953},
    {1500,1630,L"推奨",L"추천",1672,1743},
    {1500,1910,L"現在のパーティ",L"현재 파티",1775,1846},
    {1476,2360,L"矢印をタップしてください",L"화살표를 탭해 주세요",1960,2045}
};

inline constexpr Slot panel[]{
    {1646,2194,L"限界突破",L"한계 돌파",441,598},
    {1030,1280,L"攻撃力",L"공격력",1365,1460},
    {1030,1280,L"防御力",L"방어력",1504,1595}
};
inline constexpr Slot advance[]{
    {1752,2088,L"タップで次へ",L"탭하여 다음으로",1996,2090},
    {1570,2270,L"画面をタップして次へ",L"화면을 탭하여 다음으로",1880,1975},
    {1570,2270,L"画面をタップして次へ",L"화면을 탭하여 다음으로",1950,2040},
    {3684,3810,L"次へ",L"다음",2051,2142}
};
inline constexpr Slot power[]{
    {2079,2205,L"推奨",L"추천",898,982},
    {2743,2988,L"推奨属性",L"추천 속성",898,982}
};
struct Element { int x, dy; const wchar_t* ja; const wchar_t* ko; };
inline constexpr Element elements[]{
    {795,235,L"火",L"화염"},{1725,235,L"水",L"물"},{2660,235,L"木",L"나무"},
    {795,515,L"光",L"빛"},{1725,515,L"闇",L"어둠"},{2660,515,L"無",L"무"}
};
inline constexpr Slot gachaControls[]{
    {2458,2788,L"ガチャの切替",L"뽑기 전환",2052,2140},
    {2956,3386,L"クイックメニュー",L"퀵 메뉴",2052,2140}
};
}
}
}
