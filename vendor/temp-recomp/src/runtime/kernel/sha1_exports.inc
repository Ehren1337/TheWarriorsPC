// From the bundled runtime. See console_sha1.cpp for its MIT notice.

KERNEL_EXPORT(335, XcSHAInit, 1) {
    crypto::ShaInit(HostPtr(a[0]));
    return 0;
}

KERNEL_EXPORT(336, XcSHAUpdate, 3) {
    crypto::ShaUpdate(HostPtr(a[0]), static_cast<const uint8_t*>(HostPtr(a[1])), a[2]);
    return 0;
}

KERNEL_EXPORT(337, XcSHAFinal, 2) {
    crypto::ShaFinal(HostPtr(a[0]), static_cast<uint8_t*>(HostPtr(a[1])));
    return 0;
}

KERNEL_EXPORT(340, XcHMAC, 7) {
    const auto* first = a[2] ? static_cast<const uint8_t*>(HostPtr(a[2])) : nullptr;
    const auto* second = a[4] ? static_cast<const uint8_t*>(HostPtr(a[4])) : nullptr;
    crypto::Hmac(static_cast<const uint8_t*>(HostPtr(a[0])), a[1], first, a[3],
                 second, a[5], static_cast<uint8_t*>(HostPtr(a[6])));
    return 0;
}
