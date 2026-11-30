' QL/32 common selector constants
CONST KChannelCount = 0
CONST KChannelHandle = 1
CONST KChannelType = 2
' SYSINFO$ selector values
CONST KSysVersion = 0
CONST KSysBuild = 1
CONST KSysPlatform = 2
CONST KSysDisplay = 3
CONST KSysInput = 4
CONST KSysStorage = 5
CONST KSysFeatures = 6
' CAPABILITY(query$) result values
CONST KCapabilityUnknown = -1
CONST KCapabilityNo = 0
CONST KCapabilityYes = 1
' Built-in bitmap font handles
CONST KFontDefault = 0
CONST KFontSmall = 1
CONST KFontNormal = 2
CONST KFontLarge = 3
CONST KFontTitle = 4
CONST KFontTiny = 5
' FONT/GFONT style flags; combine Bold and Underline with BOR()
CONST KFontStyleNormal = 0
CONST KFontStyleBold = 1
CONST KFontStyleUnderline = 2
' GETFONT metric selectors
CONST KFontMetricWidth = 0
CONST KFontMetricHeight = 1
CONST KFontMetricAscent = 2
CONST KFontMetricLineHeight = 3
CONST KFontMetricFirstCharacter = 4
CONST KFontMetricCharacterCount = 5
CONST KFontMetricMaxAdvance = 6
' OPTION math precision values
CONST KOptMathDouble = 0
CONST KOptMathSingle = 1
' ESP32 CPU frequency options in MHz; ignored on host targets
CONST KEspCpuFreq80 = 80
CONST KEspCpuFreq160 = 160
CONST KEspCpuFreq240 = 240
' Graphics update modes for GUPDATE
CONST KGupdateOff = 0
CONST KGupdateOn = 1
CONST KGupdateAuto = 1
' IPRINT and BUSY display modes
CONST KInfoFlashOff = 0
CONST KInfoFlashText = 1
CONST KInfoFlashPaperInk = 2
' OPEN device kinds
CONST KDeviceFile = 1
CONST KDeviceSerial = 2
CONST KDeviceNull = 3
CONST KDeviceWindow = 4
CONST KDeviceGPIO = 5
CONST KDeviceADC = 6
CONST KDeviceSPI = 7
CONST KDeviceI2C = 8
CONST KDeviceParallel = 9
CONST KDeviceIrDA = 10
CONST KDeviceCapTouch = 11
CONST KDeviceTimer = 12
CONST KDeviceTouch = 13
' Touch channel event types
CONST KTouchDown = 1
CONST KTouchMove = 2
CONST KTouchUp = 3
CONST KTouchCancel = 4
' GPIO modes and pulls
CONST KPinInput = 0
CONST KPinOutput = 1
CONST KPinInputOutput = 2
CONST KPinMode = 100
CONST KPinInitialValue = 101
CONST KPullNone = 0
CONST KPullUp = 1
CONST KPullDown = 2
' ADC resolution and timer modes
CONST KAdcResolution12 = 12
CONST KTimerOneShot = 0
CONST KTimerPeriodic = 1
' DINIT dialog layout flags; combine with BOR(flag1, flag2)
CONST KDlgButRight = 1
CONST KDlgNoTitle = 2
CONST KDlgFillScreen = 4
CONST KDlgNoDrag = 8
CONST KDlgDensePack = 16
CONST KDlgHideButtons = 32
CONST KDlgPosTopLeft = 64
CONST KDlgPosTopRight = 128
CONST KDlgPosBottomLeft = 256
CONST KDlgPosBottomRight = 512
' Serial configuration
CONST KSerial8N1 = 0
CONST KFlowNone = 0
CONST KFlowRtsCts = 1
CONST KFlowXonXoff = 2
' FREE() heap memory selectors
CONST KFreeTotal = 0
CONST KFreeContiguous = 1
CONST KFreeFragments = 2
CONST KFreeAllocated = 3
' TASK and GETTASK selectors, plus TASKRESULT selectors
CONST KTaskWait = 1
CONST KTaskSupervisor = 2
CONST KTaskResultStatus = 1
CONST KTaskResultChannels = 2
CONST KTaskResultErrorCode = 3
CONST KTaskResultErrorDetail = 4
CONST KTaskResultKind = 5
CONST KTaskResultPriority = 6
CONST KTaskResultResumePriority = 7
CONST KTaskResultCanvasOriginX = 8
CONST KTaskResultCanvasOriginY = 9
CONST KTaskResultCanvasWidth = 10
CONST KTaskResultCanvasHeight = 11
CONST KTaskCount = 0
CONST KTaskHandle = 1

REM Application language services (QL/32-specific)
CONST KDeviceDirectory = 14
CONST KDirSortNone = 0
CONST KDirExcludeFolders = 0
CONST KDirIncludeFolders = 1
CONST KDirSortNameAscending = 2
CONST KDirSortNameDescending = 4
CONST KDirSortDateAscending = 8
CONST KDirSortDateDescending = 16
CONST KDirSortSizeAscending = 32
CONST KDirSortSizeDescending = 64
CONST KDirIsDirectory = 1
CONST KDirSize = 2
CONST KDirFlags = 3
CONST KDirKnownFields = 4
CONST KDirDateTime = 5
CONST KDirKnownSize = 1
CONST KDirKnownDateTime = 2
CONST KDirKnownFlags = 4
CONST KDirFlagHidden = 1
CONST KDirFlagReadOnly = 2
CONST KDirFlagSystem = 4
CONST KDirFlagArchive = 8
CONST KKeySpace = 32
CONST KKeyEnter = 1114112
CONST KKeyEscape = 1114113
CONST KKeyBackspace = 1114114
CONST KKeyTab = 1114115
CONST KKeyInsert = 1114116
CONST KKeyDelete = 1114117
CONST KKeyHome = 1114118
CONST KKeyEnd = 1114119
CONST KKeyPageUp = 1114120
CONST KKeyPageDown = 1114121
CONST KKeyLeft = 1114122
CONST KKeyRight = 1114123
CONST KKeyUp = 1114124
CONST KKeyDown = 1114125
CONST KKeyF1 = 1114126
CONST KKeyF2 = 1114127
CONST KKeyF3 = 1114128
CONST KKeyF4 = 1114129
CONST KKeyF5 = 1114130
CONST KKeyF6 = 1114131
CONST KKeyF7 = 1114132
CONST KKeyF8 = 1114133
CONST KKeyF9 = 1114134
CONST KKeyF10 = 1114135
CONST KKeyF11 = 1114136
CONST KKeyF12 = 1114137
CONST KErrNone = 0
CONST KErrGeneralFailure = 1
CONST KErrInvalidArgument = 2
CONST KErrSyntax = 3
CONST KErrTypeMismatch = 4
CONST KErrOutOfRange = 5
CONST KErrNumericOverflow = 6
CONST KErrDivisionByZero = 7
CONST KErrOutOfMemory = 8
CONST KErrInvalidPath = 9
CONST KErrNotFound = 10
CONST KErrPermissionDenied = 11
CONST KErrIoError = 12
CONST KErrServiceUnavailable = 13
CONST KErrInvalidHandle = 14
CONST KErrInvalidTaskId = 15
CONST KErrInvalidTaskState = 16
CONST KErrTaskCancelled = 17
CONST KErrTaskLimit = 18
CONST KErrUnsupportedOperation = 19
CONST KErrInvalidSelector = 20
CONST KErrTaskStillRunning = 21
' MODE statement and MODE(selector) query values
CONST KModeCurrent = 0
CONST KModeOptions = 1
CONST KVgaMode320x200 = 0
CONST KVgaMode320x240 = 1
CONST KVgaMode400x300 = 2
CONST KVgaMode640x400 = 3
CONST KVgaMode640x480 = 4
CONST KVgaDisplayOptionsDefault = 0
CONST KVgaDisplayOptionDoubleBuffered = 1
CONST KOpenResourceBusy = -22

' FILETYPE() results
CONST KFileMissing = -1
CONST KFileRegular = 0
CONST KFileDir = 1

' LIST FORMAT settings (QL/32-specific)
CONST KListRaw = 0
CONST KListIndent = 1
CONST KListColour = 2
CONST KListBoth = 3
