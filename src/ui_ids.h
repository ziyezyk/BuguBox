// ui_ids.h —— Studio 主界面事件 id 常量表（页面注册命中区 / 外壳分发点击共用）
//
// 集中定义避免两侧字符串字面量拼写漂移；Prefix 后缀表示动态 id 前缀（后面拼下标或枚举值）。
#pragma once

namespace studio {
namespace ui {
namespace ids {

// chart
inline constexpr const wchar_t* kChartPrefix = L"chart.";

// editor
inline constexpr const wchar_t* kEditorAtPrefix = L"editor.at.";
inline constexpr const wchar_t* kEditorBack = L"editor.back";
inline constexpr const wchar_t* kEditorClear = L"editor.clear";
inline constexpr const wchar_t* kEditorFold = L"editor.fold";
inline constexpr const wchar_t* kEditorFoldAction = L"editor.fold.action";
inline constexpr const wchar_t* kEditorGapPrefix = L"editor.gap.";
inline constexpr const wchar_t* kEditorHoldPrefix = L"editor.hold.";
inline constexpr const wchar_t* kEditorLanePrefix = L"editor.lane.";
inline constexpr const wchar_t* kEditorMetaBpm = L"editor.meta.bpm";
inline constexpr const wchar_t* kEditorMetaInstrumentRecorder = L"editor.meta.instrument.recorder";
inline constexpr const wchar_t* kEditorMetaInstrumentGuitar = L"editor.meta.instrument.guitar";
inline constexpr const wchar_t* kEditorMetaStep = L"editor.meta.step";
inline constexpr const wchar_t* kEditorMetaDifficulty = L"editor.meta.difficulty";
inline constexpr const wchar_t* kEditorMetaTitle = L"editor.meta.title";
inline constexpr const wchar_t* kEditorMultiPrefix = L"editor.multi.";
inline constexpr const wchar_t* kEditorNotePrefix = L"editor.note.";
inline constexpr const wchar_t* kEditorPreview = L"editor.preview";
inline constexpr const wchar_t* kEditorQuantize = L"editor.quantize";
inline constexpr const wchar_t* kEditorRecord = L"editor.record";
inline constexpr const wchar_t* kEditorRedo = L"editor.redo";
inline constexpr const wchar_t* kEditorRowPrefix = L"editor.row.";
inline constexpr const wchar_t* kEditorSave = L"editor.save";
inline constexpr const wchar_t* kEditorScroll = L"editor.scroll";
inline constexpr const wchar_t* kEditorSeek = L"editor.seek";
inline constexpr const wchar_t* kEditorSplit = L"editor.split";
inline constexpr const wchar_t* kEditorTrack = L"editor.track";
inline constexpr const wchar_t* kEditorUndo = L"editor.undo";
inline constexpr const wchar_t* kEditorViewPrefix = L"editor.view.";
inline constexpr const wchar_t* kEditorXHeadPrefix = L"editor.xh.";   // 布谷接盘：x头（可编辑）
inline constexpr const wchar_t* kEditorXTailPrefix = L"editor.xt.";   // 布谷接盘：x尾（长条可编辑）
inline constexpr const wchar_t* kEditorZoomPrefix = L"editor.zoom.";
inline constexpr const wchar_t* kEditorZoomFit = L"editor.zoom.fit";
inline constexpr const wchar_t* kEditorZoomIn = L"editor.zoom.in";
inline constexpr const wchar_t* kEditorZoomOut = L"editor.zoom.out";

// fold
inline constexpr const wchar_t* kFoldPrefix = L"fold.";
inline constexpr const wchar_t* kFoldApply = L"fold.apply";
inline constexpr const wchar_t* kFoldCancel = L"fold.cancel";
inline constexpr const wchar_t* kFoldClose = L"fold.close";
inline constexpr const wchar_t* kFoldKeysPrefix = L"fold.keys.";
inline constexpr const wchar_t* kFoldHoriz2K = L"fold.horiz2k";   // 布谷快跑（2 键横移折叠）
inline constexpr const wchar_t* kFoldModePrefix = L"fold.mode.";   // 玩法模式按钮（1 布谷接盘 / 3 布谷传说 / 4 布谷御环占位）
inline constexpr const wchar_t* kFoldUnfold = L"fold.unfold";

// import
inline constexpr const wchar_t* kImportPrefix = L"import.";
inline constexpr const wchar_t* kImportClose = L"import.close";
inline constexpr const wchar_t* kImportCopy = L"import.copy";

// key
inline constexpr const wchar_t* kKeyBindPrefix = L"key.bind.";
inline constexpr const wchar_t* kHorizKeyPrefix = L"key.horiz.";       // 键组（2K F/J 轨、1K）：已有键块（点击改绑）
inline constexpr const wchar_t* kHorizDelPrefix = L"key.horiz_del.";   // 键组：键块右侧 ×（移除）
inline constexpr const wchar_t* kHorizAddPrefix = L"key.horiz_add.";   // 键组：＋ 添加
inline constexpr const wchar_t* kBrickKeyPrefix = L"key.brick.";       // 布谷接盘键组：左移 / 右移 / 加速 改键块
inline constexpr const wchar_t* kStageKeyPrefix = L"key.stage.";       // 布谷传说键组：左 / 上 / 右 切盾改键块
inline constexpr const wchar_t* kDefenseKeyPrefix = L"key.defense.";   // 布谷御环键组：上 / 下 / 左 / 右 八方向改键块

// lib
inline constexpr const wchar_t* kLibConvertJson = L"lib.convert_json";
inline constexpr const wchar_t* kLibConvertMidi = L"lib.convert_midi";
inline constexpr const wchar_t* kLibDelete = L"lib.delete";
inline constexpr const wchar_t* kLibEdit = L"lib.edit";
inline constexpr const wchar_t* kLibFavorite = L"lib.favorite";
inline constexpr const wchar_t* kLibFilterPrefix = L"lib.filter.";
inline constexpr const wchar_t* kLibFoldtypePrefix = L"lib.foldtype.";
inline constexpr const wchar_t* kLibModePrefix = L"lib.mode.";   // 折叠库玩法模式按钮（布谷接盘 / 布谷快跑 / 布谷传说 / 布谷御环）
inline constexpr const wchar_t* kLibImport = L"lib.import";
inline constexpr const wchar_t* kLibList = L"lib.list";
inline constexpr const wchar_t* kLibNew = L"lib.new";
inline constexpr const wchar_t* kLibPlay = L"lib.play";
inline constexpr const wchar_t* kLibScroll = L"lib.scroll";
inline constexpr const wchar_t* kLibSearch = L"lib.search";

// nav
inline constexpr const wchar_t* kNavEditor = L"nav.editor";
inline constexpr const wchar_t* kNavLibrary = L"nav.library";
inline constexpr const wchar_t* kNavSettings = L"nav.settings";

// side（左下角版本状态卡：整卡可点，始终跳转 Releases 下载页）
inline constexpr const wchar_t* kSideUpdate = L"side.update";

// pick
inline constexpr const wchar_t* kPickPrefix = L"pick.";
inline constexpr const wchar_t* kPickCancel = L"pick.cancel";
inline constexpr const wchar_t* kPickForeground = L"pick.foreground";
inline constexpr const wchar_t* kPickRowPrefix = L"pick.row.";
inline constexpr const wchar_t* kPickScroll = L"pick.scroll";

// quant
inline constexpr const wchar_t* kQuantPrefix = L"quant.";
inline constexpr const wchar_t* kQuantApply = L"quant.apply";
inline constexpr const wchar_t* kQuantCancel = L"quant.cancel";
inline constexpr const wchar_t* kQuantGridPrefix = L"quant.grid.";
inline constexpr const wchar_t* kQuantStrengthPrefix = L"quant.strength.";

// risk
inline constexpr const wchar_t* kRiskPrefix = L"risk.";
inline constexpr const wchar_t* kRiskAck = L"risk.ack";
inline constexpr const wchar_t* kRiskCancel = L"risk.cancel";
inline constexpr const wchar_t* kRiskScroll = L"risk.scroll";

// set
inline constexpr const wchar_t* kSetAuthOpen = L"set.auth_open";
inline constexpr const wchar_t* kSetAutocalToggle = L"set.autocal_toggle";
inline constexpr const wchar_t* kSetAutoplayRevoke = L"set.autoplay_revoke";
inline constexpr const wchar_t* kSetAutoplayToggle = L"set.autoplay_toggle";
inline constexpr const wchar_t* kSetClickthroughToggle = L"set.clickthrough_toggle";
inline constexpr const wchar_t* kSetFpsMinus = L"set.fps.minus";
inline constexpr const wchar_t* kSetFpsPlus = L"set.fps.plus";
inline constexpr const wchar_t* kSetConvertJson = L"set.convert_json";
inline constexpr const wchar_t* kSetConvertMidi = L"set.convert_midi";
inline constexpr const wchar_t* kSetHudToggle = L"set.hud_toggle";
inline constexpr const wchar_t* kSetJudgeRectToggle = L"set.judge_rect_toggle";
inline constexpr const wchar_t* kSetJudge0 = L"set.judge.0";
inline constexpr const wchar_t* kSetJudge1 = L"set.judge.1";
inline constexpr const wchar_t* kSetBrickKbd = L"set.brick.kbd";
inline constexpr const wchar_t* kSetBrickMouse = L"set.brick.mouse";
inline constexpr const wchar_t* kSetJudgeMinus = L"set.judge.minus";
inline constexpr const wchar_t* kSetJudgePlus = L"set.judge.plus";
inline constexpr const wchar_t* kSetKeysCard = L"set.keys_card";
inline constexpr const wchar_t* kSetKeysBack = L"set.keys_back";
inline constexpr const wchar_t* kSetKeysReset = L"set.keys_reset";
inline constexpr const wchar_t* kSetMoreKeysCard = L"set.more_keys_card";   // 更多玩法键位设置入口卡
inline constexpr const wchar_t* kSetMoreKeysBack = L"set.more_keys_back";   // 更多玩法键位设置返回
inline constexpr const wchar_t* kSetMeasureSave = L"set.measure.save";
inline constexpr const wchar_t* kSetOpenCharts = L"set.open_charts";
inline constexpr const wchar_t* kSetOpenDir = L"set.open_dir";
inline constexpr const wchar_t* kSetOpenIni = L"set.open_ini";
inline constexpr const wchar_t* kSetOpenLog = L"set.open_log";
inline constexpr const wchar_t* kSetPanelToggle = L"set.panel_toggle";
inline constexpr const wchar_t* kSetRealign = L"set.realign";
inline constexpr const wchar_t* kSetReset = L"set.reset";
inline constexpr const wchar_t* kSetSponsorPage = L"set.sponsor_page";
inline constexpr const wchar_t* kSetSponsorHome = L"set.sponsor_home";
inline constexpr const wchar_t* kSetSponsorGithub = L"set.sponsor_github";
inline constexpr const wchar_t* kSetSpeedMinus = L"set.speed.minus";
inline constexpr const wchar_t* kSetSpeedPlus = L"set.speed.plus";
inline constexpr const wchar_t* kSetSpeedValue = L"set.speed.value";
inline constexpr const wchar_t* kSetTabPrefix = L"set.tab.";
inline constexpr const wchar_t* kSetScroll = L"set.scroll";
inline constexpr const wchar_t* kSetTargetAdd = L"set.target.add";
inline constexpr const wchar_t* kSetUpdateCard = L"set.update_card";
inline constexpr const wchar_t* kSetTargetDelPrefix = L"set.target.del.";
inline constexpr const wchar_t* kSetTargetRowPrefix = L"set.target.row.";
inline constexpr const wchar_t* kSetVisualMinus = L"set.visual.minus";
inline constexpr const wchar_t* kSetVisualPlus = L"set.visual.plus";

// welcome
inline constexpr const wchar_t* kWelcomePrefix = L"welcome.";
inline constexpr const wchar_t* kWelcomeSponsor = L"welcome.sponsor";
inline constexpr const wchar_t* kWelcomeHome = L"welcome.home";
inline constexpr const wchar_t* kWelcomeDownload = L"welcome.download";
inline constexpr const wchar_t* kWelcomeOk = L"welcome.ok";

} // namespace ids
} // namespace ui
} // namespace studio
