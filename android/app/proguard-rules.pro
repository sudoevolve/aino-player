# 保留 JNI 反射调用的桥接类与字段
-keep class com.aino.player.core.HttpBridge { *; }
-keep class com.aino.player.core.HttpBridgeResponse { *; }
-keep class com.aino.player.core.NativeCore { *; }
-dontwarn okhttp3.**
-dontwarn okio.**
