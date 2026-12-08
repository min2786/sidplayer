// 실행 기록: 화면(로그 창)과 파일(%APPDATA%\SID Player\logs)에 함께 남깁니다. 멈춤·강제 종료도 기록합니다.
#pragma once
#include <string>
#include <vector>
enum LogLevel { LogInfo, LogWarn, LogError };
struct LogLine { LogLevel level; std::string text; };
void logStart(bool test);
void logEnd();
void logLine(LogLevel l, const std::string& s);
std::vector<LogLine> logTail();
unsigned logVersion();
std::wstring logDir();
bool logLastCrashed();           // 지난번에 비정상 종료됐는지
void logBeat();                  // 화면 스레드가 살아 있다는 신호
void logModal(int d);            // 파일 열기 창처럼 기다리는 것이 정상인 구간 (+1 / -1)
