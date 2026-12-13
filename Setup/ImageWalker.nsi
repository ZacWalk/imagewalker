Unicode True

!include "MUI2.nsh"
!include "WinVer.nsh"
!include "x64.nsh"

; tools\package-release.ps1 defines PRODUCT_ID - 30 for ImageWalker 3.0, legacy for the Legacy Collection - with
; PRODUCT_VERSION (four numbers), DISPLAY_VERSION, PAYLOAD_DIR and RELEASE_DIR; ARCH for ImageWalker 3.0, whose setup
; carries one build - x64 or x86 - while the Legacy Collection's carries both; and SIGN_TOOL, CERTIFICATE and
; TIMESTAMP_URL when it signs.
!define PUBLISHER "Zac Walker"
!define UNINSTALL_ROOT "Software\Microsoft\Windows\CurrentVersion\Uninstall"
; The ImageWalker Collection, 3.0.0.0 to 3.0.0.7, installed all five editions into one folder under this uninstall
; entry, with their shortcuts in this Start folder. Each product takes its own editions over from it.
!define COLLECTION_KEY "${UNINSTALL_ROOT}\ImageWalkerCollection"
!define COLLECTION_SHORTCUTS "$SMPROGRAMS\ImageWalker Collection"

!if "${PRODUCT_ID}" == "30"
    !define PRODUCT "ImageWalker 3.0"
    !define UNINSTALL_KEY "${UNINSTALL_ROOT}\ImageWalker30"
    ; A setup for each build, each installing on its own Windows alone. The 64-bit build's keeps the name of the setup
    ; that carried both, which ImageWalker 3.0.0.9 and earlier update from.
    !if "${ARCH}" == "x64"
        !define SETUP_FILE "imagewalker-3.0-setup.exe"
        !define WINDOWS_BITS "64-bit"
        !define OTHER_BITS "32-bit"
        !define OTHER_SETUP "imagewalker-3.0-setup-x86.exe"
    !else if "${ARCH}" == "x86"
        !define SETUP_FILE "imagewalker-3.0-setup-x86.exe"
        !define WINDOWS_BITS "32-bit"
        !define OTHER_BITS "64-bit"
        !define OTHER_SETUP "imagewalker-3.0-setup.exe"
    !else
        !error "Define ARCH as x64 or x86."
    !endif
    ; Its one shortcut sits at the top of Start.
    !define SHORTCUT_DIR "$SMPROGRAMS"
    !define ICON_EDITION 30
    !define WELCOME_TEXT "Install ImageWalker 3.0 for ${WINDOWS_BITS} Windows.$\r$\n$\r$\nSetup adds ImageWalker 3.0 to Start. ImageWalker 1.0 to 2.3 are a separate download, the ImageWalker Legacy Collection."
    !macro ImageWalkerVersions Action
        !insertmacro ${Action} 30 "3.0"
    !macroend
!else if "${PRODUCT_ID}" == "legacy"
    !ifdef ARCH
        !error "The Legacy Collection's one setup carries both builds: define no ARCH."
    !endif
    !define PRODUCT "ImageWalker Legacy Collection"
    ; The Legacy Collection keeps the Collection's uninstall entry, so it updates a Collection install in its folder.
    !define UNINSTALL_KEY "${COLLECTION_KEY}"
    !define SETUP_FILE "imagewalker-legacy-setup.exe"
    !define SHORTCUT_DIR "$SMPROGRAMS\${PRODUCT}"
    !define SHORTCUT_FOLDER
    !define ICON_EDITION 23
    !define WELCOME_TEXT "Install ImageWalker 1.0, 2.0, 2.2 and 2.3 side by side.$\r$\n$\r$\nSetup picks the right 32-bit or 64-bit build for this PC. Choose an edition from the ImageWalker Legacy Collection folder in Start. ImageWalker 3.0 is a separate download."
    !macro ImageWalkerVersions Action
        !insertmacro ${Action} 10 "1.0"
        !insertmacro ${Action} 20 "2.0"
        !insertmacro ${Action} 22 "2.2"
        !insertmacro ${Action} 23 "2.3"
    !macroend
!else
    !error "Define PRODUCT_ID as 30 or legacy."
!endif

Var PreflightPath
!if "${PRODUCT_ID}" == "30"
    Var CollectionDir
!endif

Name "${PRODUCT}"
OutFile "${RELEASE_DIR}\${SETUP_FILE}"
InstallDir "$LOCALAPPDATA\Programs\${PRODUCT}"
InstallDirRegKey HKCU "${UNINSTALL_KEY}" "InstallLocation"
RequestExecutionLevel user
SetCompressor /SOLID lzma

VIProductVersion "${PRODUCT_VERSION}"
VIAddVersionKey "ProductName" "${PRODUCT}"
VIAddVersionKey "ProductVersion" "${DISPLAY_VERSION}"
VIAddVersionKey "FileDescription" "${PRODUCT} Setup"
VIAddVersionKey "FileVersion" "${PRODUCT_VERSION}"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "LegalCopyright" "Copyright (c) Zac Walker"

; The four squares tools\generate_icon.py draws: Setup's and the uninstaller's icon, rows of photographs over the
; squares on the welcome and finish pages, and the squares at the right of the other pages' header.
!define MUI_ICON "..\src30\Res\ImageWalker.ico"
!define MUI_UNICON "..\src30\Res\ImageWalker.ico"
!define MUI_HEADERIMAGE
!define MUI_HEADERIMAGE_RIGHT
!define MUI_HEADERIMAGE_BITMAP "installer-header.bmp"
!define MUI_HEADERIMAGE_UNBITMAP "installer-header.bmp"
!define MUI_WELCOMEFINISHPAGE_BITMAP "installer-welcome.bmp"
BrandingText "${PRODUCT} ${DISPLAY_VERSION}"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "${WELCOME_TEXT}"
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

!ifdef SIGN_TOOL
    !uninstfinalize '"${SIGN_TOOL}" sign /fd SHA256 /sha1 ${CERTIFICATE} /d "${PRODUCT} Uninstaller" /tr "${TIMESTAMP_URL}" /td SHA256 "%1"' = 0
!endif

!macro FileX64 Id Label
    File "${PAYLOAD_DIR}\x64\imagewalker${Id}.exe"
    IfErrors install_failed
!macroend

!macro FileX86 Id Label
    File "${PAYLOAD_DIR}\x86\imagewalker${Id}.exe"
    IfErrors install_failed
!macroend

!macro MakeShortcut Id Label
    CreateShortcut "${SHORTCUT_DIR}\ImageWalker ${Label}.lnk" "$INSTDIR\imagewalker${Id}.exe"
    IfErrors install_failed
!macroend

; Read the package script's generated Delete lines as data. Use the same
; exact names for extraction, preflight and removal, not a wildcard on disk.
!define /file LicenseManifest "${PAYLOAD_DIR}\ImageWalkerLicenses.nsh"
!macro LicenseFiles Action
    !searchparse `${LicenseRemaining}` `Delete "$INSTDIR\Licenses\` LicenseName `"` LicenseTail
    !insertmacro ${Action} "Licenses\${LicenseName}"
    !undef LicenseName
    !define /redef LicenseRemaining `${LicenseTail}`
    !undef LicenseTail
    !if `${LicenseRemaining}` != ""
        !insertmacro LicenseFiles ${Action}
    !endif
!macroend

!macro SharedFiles Action
    !insertmacro ${Action} "Readme.txt"
    !if "${PRODUCT_ID}" == "legacy"
        !insertmacro ${Action} "dic\en_GB.aff"
        !insertmacro ${Action} "dic\en_GB.dic"
        !insertmacro ${Action} "dic\en_US.aff"
        !insertmacro ${Action} "dic\en_US.dic"
    !endif
    !define LicenseRemaining `${LicenseManifest}`
    !insertmacro LicenseFiles ${Action}
    !undef LicenseRemaining
!macroend

!macro InstallShared RelativePath
    File "/oname=$INSTDIR\${RelativePath}" "${PAYLOAD_DIR}\shared\${RelativePath}"
    IfErrors install_failed
!macroend

!macro RemoveManaged Path
    Delete "${Path}"
    IfErrors uninstall_failed
!macroend

!macro RemoveEdition Id Label
    !insertmacro RemoveManaged "$INSTDIR\imagewalker${Id}.exe"
    !insertmacro RemoveManaged "${SHORTCUT_DIR}\ImageWalker ${Label}.lnk"
!macroend

!macro RemoveShared RelativePath
    !insertmacro RemoveManaged "$INSTDIR\${RelativePath}"
!macroend

!macro CheckManagedPath Path ExpectedDirectoryBit
    StrCpy $PreflightPath "${Path}"
    StrCpy $0 ${ExpectedDirectoryBit}
    !ifdef __UNINSTALL__
        Call un.CheckManagedPath
    !else
        Call CheckManagedPath
    !endif
    IfErrors preflight_failed
!macroend

!macro CheckEdition Id Label
    !insertmacro CheckManagedPath "$INSTDIR\imagewalker${Id}.exe" 0
    !insertmacro CheckManagedPath "${SHORTCUT_DIR}\ImageWalker ${Label}.lnk" 0
!macroend

!macro CheckShared RelativePath
    !insertmacro CheckManagedPath "$INSTDIR\${RelativePath}" 0
!macroend

!macro Preflight
    !insertmacro CheckManagedPath "$INSTDIR" 0x10
    !if "${PRODUCT_ID}" == "legacy"
        !insertmacro CheckManagedPath "$INSTDIR\dic" 0x10
    !endif
    !insertmacro CheckManagedPath "$INSTDIR\Licenses" 0x10
    !insertmacro CheckManagedPath "${SHORTCUT_DIR}" 0x10
    !insertmacro ImageWalkerVersions CheckEdition
    !insertmacro SharedFiles CheckShared
    !insertmacro CheckManagedPath "$INSTDIR\Uninstall.exe" 0
!macroend

; What each product takes over from a Collection install: 3.0 moves its settings, tools file and undo history into
; its own folder and removes the Collection's copy of it; the Legacy Collection, installed in the Collection's
; folder, removes 3.0 from it and the Collection's Start folder. Either order leaves the same result.
!if "${PRODUCT_ID}" == "30"
    !macro PreflightCollection
        ${If} $CollectionDir != ""
            !insertmacro CheckManagedPath "$CollectionDir\imagewalker30.exe" 0
            !insertmacro CheckManagedPath "$CollectionDir\imagewalker30.ini" 0
            !insertmacro CheckManagedPath "$CollectionDir\imagewalker30-tools.json" 0
            !insertmacro CheckManagedPath "$CollectionDir\imagewalker30.undo" 0x10
            !insertmacro CheckManagedPath "${COLLECTION_SHORTCUTS}\ImageWalker 3.0.lnk" 0
        ${EndIf}
    !macroend

    !macro MoveFromCollection Name
        ${IfNot} ${FileExists} "$INSTDIR\${Name}"
        ${AndIf} ${FileExists} "$CollectionDir\${Name}"
            Rename "$CollectionDir\${Name}" "$INSTDIR\${Name}"
            IfErrors install_failed
        ${EndIf}
    !macroend

    !macro TakeOverCollection
        ${If} $CollectionDir != ""
            !insertmacro MoveFromCollection "imagewalker30.ini"
            !insertmacro MoveFromCollection "imagewalker30-tools.json"
            !insertmacro MoveFromCollection "imagewalker30.undo"
            Delete "$CollectionDir\imagewalker30.exe"
            IfErrors install_failed
            Delete "${COLLECTION_SHORTCUTS}\ImageWalker 3.0.lnk"
            IfErrors install_failed
            RMDir "${COLLECTION_SHORTCUTS}"
            ClearErrors
        ${EndIf}
    !macroend
!else
    !macro CollectionEditions Action
        !insertmacro ${Action} "1.0"
        !insertmacro ${Action} "2.0"
        !insertmacro ${Action} "2.2"
        !insertmacro ${Action} "2.3"
        !insertmacro ${Action} "3.0"
    !macroend

    !macro CheckCollectionShortcut Label
        !insertmacro CheckManagedPath "${COLLECTION_SHORTCUTS}\ImageWalker ${Label}.lnk" 0
    !macroend

    !macro RemoveCollectionShortcut Label
        Delete "${COLLECTION_SHORTCUTS}\ImageWalker ${Label}.lnk"
        IfErrors install_failed
    !macroend

    !macro PreflightCollection
        !insertmacro CheckManagedPath "$INSTDIR\imagewalker30.exe" 0
        !insertmacro CheckManagedPath "${COLLECTION_SHORTCUTS}" 0x10
        !insertmacro CollectionEditions CheckCollectionShortcut
    !macroend

    ; 3.0's settings, tools file and undo history stay for its own setup to move.
    !macro TakeOverCollection
        Delete "$INSTDIR\imagewalker30.exe"
        IfErrors install_failed
        !insertmacro CollectionEditions RemoveCollectionShortcut
        RMDir "${COLLECTION_SHORTCUTS}"
        ClearErrors
    !macroend
!endif

!macro DefinePathCheck Prefix FileAccess CheckDirectoryWrite
Function ${Prefix}CheckManagedPath
    ClearErrors
    System::Call 'kernel32::GetFileAttributesW(w "$PreflightPath") i.r1 ?e'
    Pop $2
    ${If} $1 = -1
        ; Only a missing file or path is safe to skip, not access denied.
        ${If} $2 <> 2
        ${AndIf} $2 <> 3
            SetErrors
        ${EndIf}
        Return
    ${EndIf}

    ; Reject unexpected directories/files and reparse points at managed paths.
    IntOp $2 $1 & 0x410
    ${If} $2 <> $0
        SetErrors
        Return
    ${EndIf}
    ${If} $0 = 0
        IntOp $2 $1 & 1 ; FILE_ATTRIBUTE_READONLY
        ${If} $2 <> 0
            SetErrors
            Return
        ${EndIf}
        ; Exclusive OPEN_EXISTING: check write/delete sharing and ACLs without
        ; truncating or deleting anything. Never follow a final-component link.
        System::Call 'kernel32::CreateFileW(w "$PreflightPath", i ${FileAccess}, i 0, p 0, i 3, i 0x00200000, p 0) p.r1'
    ${Else}
        !if ${CheckDirectoryWrite} = 1
            ; FILE_ADD_FILE with BACKUP_SEMANTICS for an existing directory.
            System::Call 'kernel32::CreateFileW(w "$PreflightPath", i 2, i 7, p 0, i 3, i 0x02200000, p 0) p.r1'
        !else
            Return ; Uninstall only attempts non-recursive directory cleanup.
        !endif
    ${EndIf}

    ${If} $1 = -1
        SetErrors
    ${Else}
        System::Call 'kernel32::CloseHandle(p r1)'
    ${EndIf}
FunctionEnd
!macroend

; Both check GENERIC_WRITE to detect running EXEs; uninstall also needs DELETE.
!insertmacro DefinePathCheck "" 0x40000000 1
!insertmacro DefinePathCheck "un." 0x40010000 0

!ifdef ARCH
    ; The other Windows has a setup of its own, which imagewalker.com offers.
    !macro RefuseOtherWindows
        MessageBox MB_YESNO|MB_ICONINFORMATION "This setup is for ${WINDOWS_BITS} Windows. ImageWalker 3.0 for ${OTHER_BITS} Windows is ${OTHER_SETUP}.$\r$\n$\r$\nOpen imagewalker.com to download it?" /SD IDNO IDNO +2
        ExecShell "open" "https://imagewalker.com/#downloads"
        SetErrorLevel 1
        Abort
    !macroend
!endif

Function .onInit
    ${IfNot} ${AtLeastWin10}
        MessageBox MB_OK|MB_ICONSTOP "${PRODUCT} requires Windows 10 or later." /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
    ${IfNot} ${IsNativeAMD64}
    ${AndIfNot} ${IsNativeIA32}
        MessageBox MB_OK|MB_ICONSTOP "This installer supports x86 and x64 PCs." /SD IDOK
        SetErrorLevel 1
        Abort
    ${EndIf}
    !ifdef ARCH
        !if "${ARCH}" == "x64"
            ${If} ${IsNativeIA32}
                !insertmacro RefuseOtherWindows
            ${EndIf}
        !else
            ${If} ${IsNativeAMD64}
                !insertmacro RefuseOtherWindows
            ${EndIf}
        !endif
    !endif
FunctionEnd

Section
    !if "${PRODUCT_ID}" == "30"
        ReadRegStr $CollectionDir HKCU "${COLLECTION_KEY}" "InstallLocation"
        ${If} $CollectionDir == $INSTDIR
            StrCpy $CollectionDir ""
        ${EndIf}
    !endif
    !insertmacro Preflight
    !insertmacro PreflightCollection

    ClearErrors
    SetOutPath "$INSTDIR"
    IfErrors install_failed
    !if "${PRODUCT_ID}" == "legacy"
        CreateDirectory "$INSTDIR\dic"
        IfErrors install_failed
    !endif
    CreateDirectory "$INSTDIR\Licenses"
    IfErrors install_failed
    !ifdef SHORTCUT_FOLDER
        CreateDirectory "${SHORTCUT_DIR}"
        IfErrors install_failed
    !endif
    !insertmacro TakeOverCollection
    !ifndef ARCH
        ; The setup carrying both builds installs the one for this PC.
        ${If} ${IsNativeAMD64}
            !insertmacro ImageWalkerVersions FileX64
        ${Else}
            !insertmacro ImageWalkerVersions FileX86
        ${EndIf}
    !else if "${ARCH}" == "x64"
        !insertmacro ImageWalkerVersions FileX64
    !else
        !insertmacro ImageWalkerVersions FileX86
    !endif

    !if "${PRODUCT_ID}" == "30"
        SetOverwrite off
        File "${PAYLOAD_DIR}\shared\imagewalker30-tools.json"
        IfErrors install_failed
        SetOverwrite on
    !endif
    !insertmacro SharedFiles InstallShared

    WriteUninstaller "$INSTDIR\Uninstall.exe"
    IfErrors install_failed
    !insertmacro ImageWalkerVersions MakeShortcut

    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayName" "${PRODUCT}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayVersion" "${DISPLAY_VERSION}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\imagewalker${ICON_EDITION}.exe"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegStr HKCU "${UNINSTALL_KEY}" "URLInfoAbout" "https://imagewalker.com/"
    WriteRegStr HKCU "${UNINSTALL_KEY}" "HelpLink" "https://github.com/ZacWalk/imagewalker/issues"
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKCU "${UNINSTALL_KEY}" "NoRepair" 1
    IfErrors install_failed
    Goto installed

preflight_failed:
    DetailPrint "Update blocked: $PreflightPath"
    MessageBox MB_OK|MB_ICONSTOP "Setup made no changes. It cannot safely replace or write to:$\r$\n$\r$\n$PreflightPath$\r$\n$\r$\nClose all ImageWalker editions and any program using this path. Check that it is writable and is not a link, then retry." /SD IDOK
    SetErrorLevel 1
    Abort
install_failed:
    MessageBox MB_OK|MB_ICONSTOP "Setup did not finish. Close all ImageWalker windows and retry from a writable folder." /SD IDOK
    SetErrorLevel 1
    Abort
installed:
SectionEnd

Section "Uninstall"
    !insertmacro Preflight

    !insertmacro ImageWalkerVersions RemoveEdition
    !insertmacro SharedFiles RemoveShared
    !insertmacro RemoveManaged "$INSTDIR\Uninstall.exe"
    !ifdef SHORTCUT_FOLDER
        RMDir "${SHORTCUT_DIR}"
    !endif
    !if "${PRODUCT_ID}" == "legacy"
        RMDir "$INSTDIR\dic"
    !endif
    RMDir "$INSTDIR\Licenses"
    RMDir "$INSTDIR"
    DeleteRegKey HKCU "${UNINSTALL_KEY}"
    Goto uninstalled

preflight_failed:
    DetailPrint "Removal blocked: $PreflightPath"
    MessageBox MB_OK|MB_ICONSTOP "Uninstall made no changes. It cannot safely remove:$\r$\n$\r$\n$PreflightPath$\r$\n$\r$\nClose all ImageWalker editions and any program using this path. Check that it is writable and is not a link, then retry." /SD IDOK
    SetErrorLevel 1
    Abort
uninstall_failed:
    MessageBox MB_OK|MB_ICONSTOP "Uninstall did not finish. Close all ImageWalker editions, check that the install folder is writable, then retry." /SD IDOK
    SetErrorLevel 1
    Abort
uninstalled:
SectionEnd
