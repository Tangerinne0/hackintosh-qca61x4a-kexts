#ifdef MANUAL_KMOD_INFO
#include <mach/mach_types.h>
#include <mach/kmod.h>

extern kern_return_t _start(kmod_info_t *, void *);
extern kern_return_t _stop(kmod_info_t *, void *);

KMOD_EXPLICIT_DECL(com.hackintosh.QCABluetoothFirmware, "1.0.0", _start, _stop)

static kern_return_t qcabt_module_start(kmod_info_t *ki, void *data) {
    (void)ki;
    (void)data;
    return KERN_SUCCESS;
}

static kern_return_t qcabt_module_stop(kmod_info_t *ki, void *data) {
    (void)ki;
    (void)data;
    return KERN_SUCCESS;
}

kmod_start_func_t *_realmain = qcabt_module_start;
kmod_stop_func_t  *_antimain = qcabt_module_stop;
#endif
