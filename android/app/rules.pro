# Names stay, so a stack trace someone sends reads as it is, with no mapping file to keep per build.
-dontobfuscate

# A panel failure's recovery travels to the app as a Serializable. Its objects come back as
# themselves only through this method, which nothing calls by name.
-keepclassmembers class * implements java.io.Serializable {
    java.lang.Object readResolve();
}
