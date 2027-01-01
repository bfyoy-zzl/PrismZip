// PasswordDialog.cpp

#include "StdAfx.h"

#include "PasswordDialog.h"
#ifndef Z7_SFX
#include <NanaZip.Modern.h>
#endif

#ifdef Z7_LANG
#include "LangUtils.h"
#endif

#ifdef Z7_LANG
static const UInt32 kLangIDs[] =
{
  IDT_PASSWORD_ENTER,
  IDX_PASSWORD_SHOW
};
#endif

void CPasswordDialog::ReadControls()
{
  _passwordEdit.GetText(Password);
  ShowPassword = IsButtonCheckedBool(IDX_PASSWORD_SHOW);
}

void CPasswordDialog::SetTextSpec()
{
  _passwordEdit.SetPasswordChar(ShowPassword ? 0: TEXT('*'));
  _passwordEdit.SetText(Password);
}

bool CPasswordDialog::OnInit()
{
  #ifdef Z7_LANG
  LangSetWindowText(*this, IDD_PASSWORD);
  LangSetDlgItems(*this, kLangIDs, Z7_ARRAY_SIZE(kLangIDs));
  #endif
  _passwordEdit.Attach(GetItem(IDE_PASSWORD_PASSWORD));
  CheckButton(IDX_PASSWORD_SHOW, ShowPassword);
  SetTextSpec();
  return CModalDialog::OnInit();
}

bool CPasswordDialog::OnButtonClicked(unsigned buttonID, HWND buttonHWND)
{
  if (buttonID == IDX_PASSWORD_SHOW)
  {
    ReadControls();
    SetTextSpec();
    return true;
  }
  return CDialog::OnButtonClicked(buttonID, buttonHWND);
}

void CPasswordDialog::OnOK()
{
  ReadControls();
  CModalDialog::OnOK();
}

INT_PTR CPasswordDialog::Create(HWND parentWindow)
{
#ifndef Z7_SFX
  if (::K7ModernAvailable())
  {
    wchar_t PwdBuf[1024]{};
    if (!Password.IsEmpty())
    {
      const size_t n = Password.Len() < 1023 ? Password.Len() : 1023;
      memcpy(PwdBuf, Password.Ptr(), n * sizeof(wchar_t));
      PwdBuf[n] = L'\0';
    }
    K7_PASSWORD_DIALOG_PARAMS Params = {};
    Params.PasswordBuffer = PwdBuf;
    Params.PasswordCapacity = static_cast<UINT32>(Z7_ARRAY_SIZE(PwdBuf));
    Params.ShowPassword = ShowPassword ? TRUE : FALSE;
    const INT Res = ::K7ModernShowPasswordDialog(parentWindow, &Params);
    if (Res == IDOK)
    {
      Password = PwdBuf;
      ShowPassword = (Params.ShowPassword != FALSE);
    }
    SecureZeroMemory(PwdBuf, sizeof(PwdBuf));
    return Res;
  }
#endif
  return CModalDialog::Create(IDD_PASSWORD, parentWindow);
}
