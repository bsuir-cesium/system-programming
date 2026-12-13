#include <windows.h>
#include <commdlg.h>
#include <stdio.h>
#include <stdlib.h>

#define IDM_SAVE 101
#define IDM_LOAD 102
#define IDM_LINE 201
#define IDM_RECT 202
#define IDM_ELLIPSE 203
#define IDM_POLYLINE 204
#define IDM_POLYGON 205
#define IDM_TEXT 206
#define IDM_PRINT_REG 207

#define MAX_PTS 50
#define MAX_SHAPES 1000

typedef struct {
  int type;
  POINT pts[MAX_PTS];
  int ptCount;
  char text[256];
} Shape;

Shape g_Shapes[MAX_SHAPES];
int g_ShapeCount = 0;
Shape g_TempShape;
BOOL g_bDrawing = FALSE;
int g_CurrentTool = IDM_LINE;

float g_Zoom = 1.0f;
float g_ViewX = 0.0f;
float g_ViewY = 0.0f;

HENHMETAFILE g_hBgEmf = NULL;

HWND g_hEdit = NULL;
WNDPROC g_OldEditProc = NULL;
float g_TextWorldX = 0, g_TextWorldY = 0;

void ClientToWorld(int cx, int cy, float *wx, float *wy) {
  *wx = (cx - g_ViewX) / g_Zoom;
  *wy = (cy - g_ViewY) / g_Zoom;
}

void DrawShape(HDC hdc, Shape *s) {
  if (s->ptCount < 1)
    return;

  SetBkMode(hdc, TRANSPARENT);

  switch (s->type) {
  case IDM_LINE:
    if (s->ptCount >= 2) {
      MoveToEx(hdc, s->pts[0].x, s->pts[0].y, NULL);
      LineTo(hdc, s->pts[1].x, s->pts[1].y);
    }
    break;
  case IDM_RECT:
    if (s->ptCount >= 2)
      Rectangle(hdc, s->pts[0].x, s->pts[0].y, s->pts[1].x, s->pts[1].y);
    break;
  case IDM_ELLIPSE:
    if (s->ptCount >= 2)
      Ellipse(hdc, s->pts[0].x, s->pts[0].y, s->pts[1].x, s->pts[1].y);
    break;
  case IDM_POLYLINE:
    if (s->ptCount >= 2)
      Polyline(hdc, s->pts, s->ptCount);
    break;
  case IDM_POLYGON:
    if (s->ptCount >= 2)
      Polygon(hdc, s->pts, s->ptCount);
    break;
  case IDM_TEXT:
    TextOutA(hdc, s->pts[0].x, s->pts[0].y, s->text, lstrlenA(s->text));
    break;
  case IDM_PRINT_REG: {
    HPEN hPen = CreatePen(PS_DASH, 1, RGB(255, 0, 0));
    HPEN hOldPen = (HPEN)SelectObject(hdc, hPen);
    HBRUSH hOldBrush = (HBRUSH)SelectObject(hdc, GetStockObject(NULL_BRUSH));
    Rectangle(hdc, s->pts[0].x, s->pts[0].y, s->pts[1].x, s->pts[1].y);
    SelectObject(hdc, hOldPen);
    SelectObject(hdc, hOldBrush);
    DeleteObject(hPen);
    break;
  }
  }
}

void DrawWorld(HDC hdc) {
  if (g_hBgEmf) {
    ENHMETAHEADER emh;
    GetEnhMetaFileHeader(g_hBgEmf, sizeof(emh), &emh);
    RECT r;
    r.left = emh.rclBounds.left;
    r.top = emh.rclBounds.top;
    r.right = emh.rclBounds.right;
    r.bottom = emh.rclBounds.bottom;
    PlayEnhMetaFile(hdc, g_hBgEmf, &r);
  }
  for (int i = 0; i < g_ShapeCount; i++)
    DrawShape(hdc, &g_Shapes[i]);
  if (g_bDrawing)
    DrawShape(hdc, &g_TempShape);
}

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
    char buf[256];
    GetWindowTextA(hwnd, buf, sizeof(buf));
    if (lstrlenA(buf) > 0 && g_ShapeCount < MAX_SHAPES) {
      Shape s = {0};
      s.type = IDM_TEXT;
      s.ptCount = 1;
      s.pts[0].x = (LONG)g_TextWorldX;
      s.pts[0].y = (LONG)g_TextWorldY;
      lstrcpyA(s.text, buf);
      g_Shapes[g_ShapeCount++] = s;
    }
    ShowWindow(hwnd, SW_HIDE);
    SetWindowTextA(hwnd, "");
    InvalidateRect(GetParent(hwnd), NULL, TRUE);
    return 0;
  }
  return CallWindowProc(g_OldEditProc, hwnd, msg, wParam, lParam);
}

void PrintRegion(HWND hWnd, Shape *region) {
  PRINTDLGA pd = {0};
  pd.lStructSize = sizeof(pd);
  pd.hwndOwner = hWnd;
  pd.Flags = PD_RETURNDC | PD_USEDEVMODECOPIES;

  if (!PrintDlgA(&pd))
    return;

  DOCINFOA di = {sizeof(DOCINFOA), "Vector Draw Print", NULL, NULL, 0};
  StartDocA(pd.hDC, &di);
  StartPage(pd.hDC);

  int x0 = min(region->pts[0].x, region->pts[1].x);
  int y0 = min(region->pts[0].y, region->pts[1].y);
  int regW = abs(region->pts[1].x - region->pts[0].x);
  int regH = abs(region->pts[1].y - region->pts[0].y);
  if (regW == 0)
    regW = 1;
  if (regH == 0)
    regH = 1;

  SetMapMode(pd.hDC, MM_ANISOTROPIC);
  SetWindowExtEx(pd.hDC, regW, regH, NULL);
  SetViewportExtEx(pd.hDC, GetDeviceCaps(pd.hDC, HORZRES),
                   GetDeviceCaps(pd.hDC, VERTRES), NULL);
  SetWindowOrgEx(pd.hDC, x0, y0, NULL);

  DrawWorld(pd.hDC);

  EndPage(pd.hDC);
  EndDoc(pd.hDC);
  DeleteDC(pd.hDC);
}

LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam,
                         LPARAM lParam) {
  switch (message) {
  case WM_CREATE: {
    HMENU hMenu = CreateMenu();
    HMENU hFile = CreatePopupMenu();
    AppendMenuA(hFile, MF_STRING, IDM_SAVE, "Save EMF...");
    AppendMenuA(hFile, MF_STRING, IDM_LOAD, "Load EMF...");
    AppendMenuA(hMenu, MF_POPUP, (UINT_PTR)hFile, "File");

    HMENU hTools = CreatePopupMenu();
    AppendMenuA(hTools, MF_STRING, IDM_LINE, "Line");
    AppendMenuA(hTools, MF_STRING, IDM_POLYLINE, "Polyline");
    AppendMenuA(hTools, MF_STRING, IDM_RECT, "Rectangle");
    AppendMenuA(hTools, MF_STRING, IDM_ELLIPSE, "Ellipse");
    AppendMenuA(hTools, MF_STRING, IDM_POLYGON, "Polygon");
    AppendMenuA(hTools, MF_STRING, IDM_TEXT, "Text (Click)");
    AppendMenuA(hTools, MF_SEPARATOR, 0, NULL);
    AppendMenuA(hTools, MF_STRING, IDM_PRINT_REG, "Print Region (Drag)");
    AppendMenuA(hMenu, MF_POPUP, (UINT_PTR)hTools, "Tools");

    SetMenu(hWnd, hMenu);
    CheckMenuItem(hMenu, g_CurrentTool, MF_CHECKED);

    g_hEdit = CreateWindowExA(
        0, "EDIT", "", WS_CHILD | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 150, 24,
        hWnd, NULL, ((LPCREATESTRUCT)lParam)->hInstance, NULL);
    SendMessageA(g_hEdit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT),
                 TRUE);
    g_OldEditProc =
        (WNDPROC)SetWindowLongPtrA(g_hEdit, GWLP_WNDPROC, (LONG_PTR)EditProc);
    break;
  }
  case WM_COMMAND: {
    int wmId = LOWORD(wParam);
    if (wmId >= IDM_LINE && wmId <= IDM_PRINT_REG) {
      CheckMenuItem(GetMenu(hWnd), g_CurrentTool, MF_UNCHECKED);
      g_CurrentTool = wmId;
      CheckMenuItem(GetMenu(hWnd), g_CurrentTool, MF_CHECKED);
      g_bDrawing = FALSE;
    } else if (wmId == IDM_SAVE) {
      OPENFILENAMEA ofn = {0};
      char szFile[260] = "drawing.emf";
      ofn.lStructSize = sizeof(ofn);
      ofn.hwndOwner = hWnd;
      ofn.lpstrFilter = "Enhanced Metafile (*.emf)\0*.emf\0All\0*.*\0";
      ofn.lpstrFile = szFile;
      ofn.nMaxFile = sizeof(szFile);
      ofn.Flags = OFN_OVERWRITEPROMPT;
      if (GetSaveFileNameA(&ofn)) {
        HDC hdcScreen = GetDC(hWnd);
        HDC hMetaDC =
            CreateEnhMetaFileA(hdcScreen, szFile, NULL, "VectorDraw\0Image\0");
        SetGraphicsMode(hMetaDC, GM_ADVANCED);
        DrawWorld(hMetaDC);
        DeleteEnhMetaFile(CloseEnhMetaFile(hMetaDC));
        ReleaseDC(hWnd, hdcScreen);
      }
    } else if (wmId == IDM_LOAD) {
      OPENFILENAMEA ofn = {0};
      char szFile[260] = "";
      ofn.lStructSize = sizeof(ofn);
      ofn.hwndOwner = hWnd;
      ofn.lpstrFilter = "Enhanced Metafile (*.emf)\0*.emf\0";
      ofn.lpstrFile = szFile;
      ofn.nMaxFile = sizeof(szFile);
      if (GetOpenFileNameA(&ofn)) {
        if (g_hBgEmf)
          DeleteEnhMetaFile(g_hBgEmf);
        g_hBgEmf = GetEnhMetaFileA(szFile);
        g_ShapeCount = 0;
        g_ViewX = g_ViewY = 0.0f;
        g_Zoom = 1.0f;
        InvalidateRect(hWnd, NULL, TRUE);
      }
    }
    break;
  }
  case WM_LBUTTONDOWN: {
    SetFocus(hWnd);
    float wx, wy;
    ClientToWorld(LOWORD(lParam), HIWORD(lParam), &wx, &wy);

    if (g_CurrentTool == IDM_TEXT) {
      g_TextWorldX = wx;
      g_TextWorldY = wy;
      SetWindowPos(g_hEdit, HWND_TOP, LOWORD(lParam), HIWORD(lParam), 0, 0,
                   SWP_NOSIZE | SWP_SHOWWINDOW);
      SetFocus(g_hEdit);
      break;
    }

    if (!g_bDrawing) {
      g_bDrawing = TRUE;
      g_TempShape.type = g_CurrentTool;
      g_TempShape.ptCount = 1;
      g_TempShape.pts[0].x = (LONG)wx;
      g_TempShape.pts[0].y = (LONG)wy;
      if (g_CurrentTool != IDM_POLYLINE && g_CurrentTool != IDM_POLYGON) {
        g_TempShape.ptCount = 2;
        g_TempShape.pts[1] = g_TempShape.pts[0];
      }
      SetCapture(hWnd);
    } else if (g_CurrentTool == IDM_POLYLINE || g_CurrentTool == IDM_POLYGON) {
      if (g_TempShape.ptCount < MAX_PTS) {
        g_TempShape.pts[g_TempShape.ptCount].x = (LONG)wx;
        g_TempShape.pts[g_TempShape.ptCount].y = (LONG)wy;
        g_TempShape.ptCount++;
      }
    }
    InvalidateRect(hWnd, NULL, TRUE);
    break;
  }
  case WM_MOUSEMOVE: {
    if (!g_bDrawing)
      break;
    float wx, wy;
    ClientToWorld(LOWORD(lParam), HIWORD(lParam), &wx, &wy);

    if (g_CurrentTool == IDM_POLYLINE || g_CurrentTool == IDM_POLYGON) {
      if (g_TempShape.ptCount < MAX_PTS) {
        g_TempShape.pts[g_TempShape.ptCount].x = (LONG)wx;
        g_TempShape.pts[g_TempShape.ptCount].y = (LONG)wy;
        g_TempShape.ptCount++;
        InvalidateRect(hWnd, NULL, TRUE);
        g_TempShape.ptCount--;
      }
    } else {
      g_TempShape.pts[1].x = (LONG)wx;
      g_TempShape.pts[1].y = (LONG)wy;
      InvalidateRect(hWnd, NULL, TRUE);
    }
    break;
  }
  case WM_LBUTTONUP: {
    if (!g_bDrawing || g_CurrentTool == IDM_POLYLINE ||
        g_CurrentTool == IDM_POLYGON)
      break;
    g_bDrawing = FALSE;
    ReleaseCapture();
    if (g_CurrentTool == IDM_PRINT_REG)
      PrintRegion(hWnd, &g_TempShape);
    else if (g_ShapeCount < MAX_SHAPES)
      g_Shapes[g_ShapeCount++] = g_TempShape;
    InvalidateRect(hWnd, NULL, TRUE);
    break;
  }
  case WM_RBUTTONDOWN: {
    if (g_bDrawing &&
        (g_CurrentTool == IDM_POLYLINE || g_CurrentTool == IDM_POLYGON)) {
      g_bDrawing = FALSE;
      ReleaseCapture();
      if (g_TempShape.ptCount > 1 && g_ShapeCount < MAX_SHAPES)
        g_Shapes[g_ShapeCount++] = g_TempShape;
      InvalidateRect(hWnd, NULL, TRUE);
    }
    break;
  }
  case WM_MOUSEWHEEL: {
    int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    int keys = GET_KEYSTATE_WPARAM(wParam);

    if ((keys & MK_CONTROL) && (keys & MK_SHIFT))
      g_Zoom *= (delta > 0) ? 1.05f : (1.0f / 1.05f);
    else if (keys & MK_CONTROL)
      g_Zoom *= (delta > 0) ? 1.2f : (1.0f / 1.2f);
    else if (keys & MK_SHIFT)
      g_ViewX += (delta > 0) ? 50.0f : -50.0f;
    else
      g_ViewY += (delta > 0) ? 50.0f : -50.0f;

    if (g_Zoom < 0.01f)
      g_Zoom = 0.01f;
    if (g_Zoom > 100.0f)
      g_Zoom = 100.0f;

    InvalidateRect(hWnd, NULL, TRUE);
    break;
  }
  case WM_PAINT: {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hWnd, &ps);

    RECT rc;
    GetClientRect(hWnd, &rc);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    HDC memDC = CreateCompatibleDC(hdc);
    HBITMAP hbm = CreateCompatibleBitmap(hdc, w, h);
    HBITMAP hbmOld = (HBITMAP)SelectObject(memDC, hbm);

    FillRect(memDC, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));

    SetGraphicsMode(memDC, GM_ADVANCED);
    XFORM xform = {g_Zoom, 0.0f, 0.0f, g_Zoom, g_ViewX, g_ViewY};
    SetWorldTransform(memDC, &xform);

    DrawWorld(memDC);

    ModifyWorldTransform(memDC, NULL, MWT_IDENTITY);
    BitBlt(hdc, 0, 0, w, h, memDC, 0, 0, SRCCOPY);

    SelectObject(memDC, hbmOld);
    DeleteObject(hbm);
    DeleteDC(memDC);

    EndPaint(hWnd, &ps);
    break;
  }
  case WM_DESTROY:
    if (g_hBgEmf)
      DeleteEnhMetaFile(g_hBgEmf);
    PostQuitMessage(0);
    break;
  default:
    return DefWindowProc(hWnd, message, wParam, lParam);
  }
  return 0;
}

int APIENTRY WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance,
                     LPSTR lpCmdLine, int nCmdShow) {
  (void)hPrevInstance;
  (void)lpCmdLine;

  WNDCLASSEXA wcex = {0};
  wcex.cbSize = sizeof(WNDCLASSEX);
  wcex.style = CS_HREDRAW | CS_VREDRAW;
  wcex.lpfnWndProc = WndProc;
  wcex.hInstance = hInstance;
  wcex.hCursor = LoadCursor(NULL, IDC_CROSS);
  wcex.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
  wcex.lpszClassName = "VectorDrawClass";

  RegisterClassExA(&wcex);

  HWND hWnd =
      CreateWindowA("VectorDrawClass", "Vector Editor", WS_OVERLAPPEDWINDOW,
                    CW_USEDEFAULT, 0, 800, 600, NULL, NULL, hInstance, NULL);
  if (!hWnd)
    return FALSE;

  ShowWindow(hWnd, nCmdShow);
  UpdateWindow(hWnd);

  MSG msg;
  while (GetMessage(&msg, NULL, 0, 0)) {
    TranslateMessage(&msg);
    DispatchMessage(&msg);
  }
  return (int)msg.wParam;
}
