// 영상파일 연결(탐색기에서 더블클릭하면 SID Player로 열기)
#pragma once
#include <string>
#include <vector>
struct AssocType { const wchar_t* ext; bool on; bool linked; std::string now; };  // on: 연결하도록 등록함, linked: 실제로 SID Player가 열림, now: 지금 여는 프로그램
std::vector<AssocType> assocList();
void assocApply(const std::vector<std::wstring>& exts);  // 이 확장자만 연결하고 나머지는 풂
void assocAll();
void assocRemove();                                      // 제거할 때 모두 되돌림
void assocOpenSettings();                                // 윈도우 기본 앱 설정
