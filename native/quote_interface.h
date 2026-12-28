#pragma once

#include <jnivm.h>

namespace witchbrew {

/// Registers `com.roblox.engine.jni.NativeQuoteInterface`. See quote_interface.cpp.
void register_quote_interface(jnivm::ENV* env);

} // namespace witchbrew
