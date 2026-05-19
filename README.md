# ZWCplusDemo

Minimal Windows C++ demo for loading a DLL and receiving messages from a local web page.

## Build

```powershell
cmake -S . -B build
cmake --build build --config Debug
```

## Run

```powershell
.\build\bin\Debug\loader.exe
```

Open `web/index.html` in a browser, send a message, and the page should show `DLL received: <message>`.

You can also test the DLL listener with PowerShell:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:18080/message -Body 'hello' -ContentType 'text/plain'
```
