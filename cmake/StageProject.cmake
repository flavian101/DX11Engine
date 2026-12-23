# cmake -DFROM=<project folder> -DTO=<folder> -P StageProject.cmake
#
# Copies a project (a folder with a .dxproject) for Game.exe to play: everything but what the editor keeps for itself. Only what changed.
file(GLOB entries "${FROM}/*")
file(COPY ${entries} DESTINATION "${TO}"
    PATTERN "*.dxproject" EXCLUDE
    PATTERN ".editor" EXCLUDE
    PATTERN ".cache" EXCLUDE
    PATTERN ".gitignore" EXCLUDE)
