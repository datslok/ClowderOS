#include "syscall/arch_prctl.h"

#include "arch/paging.h"
#include "arch/user_access.h"
#include "lib/errno.h"
#include "syscall/handlers.h"

static int64_t setBase(const struct UserBaseAccess *access, enum UserBase base, uint64_t value) {
    if (value >= USER_SPACE_END) {
        return -EPERM;
    }
    access->write(base, value);
    return 0;
}

static int64_t getBase(const struct UserBaseAccess *access, enum UserBase base, uint64_t to) {
    uint64_t value = access->read(base);
    return copyToUser(to, &value, sizeof(value)) != 0 ? -EFAULT : 0;
}

int64_t archPrctl(const struct UserBaseAccess *access, int option, uint64_t argument) {
    switch (option) {
    case ARCH_SET_GS:
        return setBase(access, USER_BASE_GS, argument);
    case ARCH_SET_FS:
        return setBase(access, USER_BASE_FS, argument);
    case ARCH_GET_FS:
        return getBase(access, USER_BASE_FS, argument);
    case ARCH_GET_GS:
        return getBase(access, USER_BASE_GS, argument);
    default:
        return -EINVAL;
    }
}

// The option is Linux's int, its high half ignored.
int64_t sysArchPrctl(struct InterruptFrame *frame) {
    static const struct UserBaseAccess CPU_BASES = {.read = segmentsReadBase, .write = segmentsWriteBase};
    return archPrctl(&CPU_BASES, (int)syscallArgument(frame, 0), syscallArgument(frame, 1));
}
