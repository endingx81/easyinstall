#pragma once
#include <windows.h>
#include <initializer_list>

// EasyInstall 밝은 테마 (2027-01-01 사용자 지시, clearMax v1.46 기준):
// 흰 배경, 네모 모서리, 그림자 없음, 옅은 테두리만으로 구분,
// 주요 버튼 파랑, 체크박스 파랑, 본문 #1F2937 / 보조 #6B7280.
// 설치 흐름·클릭 영역·동작은 바꾸지 않고 그리기만 바꾼다.
namespace EasyTheme {
// WM_INITDIALOG에서 한 번 호출. secondaryIds는 보조 회색 글자로 그릴 정적 컨트롤 ID.
void Apply(HWND hDlg, std::initializer_list<int> secondaryIds = {});
// 다이얼로그 프로시저 맨 앞에서 호출. 처리했으면 true와 result를 반환한다.
bool HandleMessage(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam, INT_PTR& result);
}
