# Imports of mediaengine.prx (DaedalusX64's Media Engine module, GPLv2):
# InitME boots the ME at a loop that runs the function a me_struct names.
	.set noreorder
#include "pspstub.s"
	STUB_START "MediaEngine",0x40090000,0x00020005
	STUB_FUNC  0x284FAFFC,InitME
	STUB_FUNC  0xE6B12941,KillME
	STUB_END
