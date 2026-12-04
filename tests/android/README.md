# Phone app tests (Robolectric)

JVM tests for the phone app: every screen builds, buttons do what they say, game import, the on-screen
controls (multi-touch, sliding between buttons, sticks, rendering) and the one-time cleanup of trace settings.

    ANDROID_HOME=/path/to/android-sdk mvn test

Needs JDK 17+, Maven, and `platforms/android-35/android.jar` in the SDK. Put these AndroidX jars in
`libs/` (each is the `classes.jar` inside the `.aar` of the same name on Google's Maven repository, or the jar
itself): `monitor-1.7.2.jar`, `espresso-idling-resource-3.6.1.jar`, `core-1.6.1.jar`, `runner-1.6.2.jar`,
`annotation-1.3.0.jar`, `tracing-1.1.0.jar`.
