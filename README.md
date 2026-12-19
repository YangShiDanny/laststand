用法：
```bash
gcc -Ofast -march=native -ffunction-sections -fdata-sections main.c -o laststand -lraylib -lm -ldl -lpthread -Wl,--gc-sections && strip --strip-all laststand && ./laststand 
```
wine:
```bash
cd dist_win && WINEDEBUG=-all wine laststand.exe
```