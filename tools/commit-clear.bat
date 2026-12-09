@echo off
set "ROOT=%~dp0.."
cd /d "%ROOT%"
rmdir /s /q %ROOT%\log
rmdir /s /q %ROOT%\simulator\win32\Resources
rmdir /s /q %ROOT%\assistserver\Debug
rmdir /s /q %ROOT%\assistserver\assistserver\Debug
rmdir /s /q %ROOT%\assistserver\vcpkg_installed
rmdir /s /q %ROOT%\assistserver\.vs
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\2d\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\editor-support\spine\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\scripting\lua-bindings\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\external\recast\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\tools\simulator\libsimulator\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\runtime-src\proj.win32\.vs
rmdir /s /q %ROOT%\frameworks\runtime-src\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\editor-support\FairyGUI-cocos2dx-master\libfairygui\proj.win32\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\2d\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\editor-support\spine\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\scripting\lua-bindings\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\external\recast\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\tools\simulator\libsimulator\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\runtime-src\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\cocos\editor-support\FairyGUI-cocos2dx-master\libfairygui\proj.win32\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\plugin\libplugin\Debug.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\plugin\libplugin\Debug
rmdir /s /q %ROOT%\frameworks\cocos2d-x\plugin\libplugin\Release.win32
rmdir /s /q %ROOT%\frameworks\cocos2d-x\plugin\libplugin\Release
echo. & pause