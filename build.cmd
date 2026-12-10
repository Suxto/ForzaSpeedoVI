@echo off
g++ -O2 -std=c++17 -shared -static -Wall -Wextra -o forza-speedo.dll src/forza_speedo.cpp -lgdiplus -lgdi32 -luser32
if errorlevel 1 exit /b %errorlevel%
echo Built forza-speedo.dll successfully.
