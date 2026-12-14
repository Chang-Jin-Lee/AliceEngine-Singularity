# SPDX-License-Identifier: MIT
# AlicePlayer — Games/<게임> 폴더를 창에서 플레이한다. Games/<게임>/Play.bat 이 이것을 부른다.
alice_executable(AlicePlayer
    FOLDER "Tools"
    SOURCES Main.cpp
    DEPS Alice.Play Alice.Runtime Alice.Render Alice.Audio user32 shell32 xinput
)
# 더블클릭으로 켤 때 콘솔 창이 뜨지 않게 GUI 앱으로 만들되, 진입점은 main 을 그대로 쓴다.
set_target_properties(AlicePlayer PROPERTIES WIN32_EXECUTABLE TRUE)
if(MSVC)
    target_link_options(AlicePlayer PRIVATE /ENTRY:mainCRTStartup)
endif()
