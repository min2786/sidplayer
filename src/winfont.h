// 윈도우 글꼴 엔진(GDI)으로 글자를 그려 작은 글씨도 또렷하게 보이게 합니다.
#pragma once
struct ImFont;
bool winFontReady();                    // 맑은 고딕이 있는지
ImFont* winFontAdd(bool bold, ImFont* merge);
