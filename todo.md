# To-Do list.

~~So. First launch on emulator wasn't that successful - it didn't loaded, cuz you needed hbmenu.~~
> Fixed. You can run it, and its even loads libroblox.so.

![Photo of Eden](/photo/eden.png)

But the main problem is: __vmem.c doesn't wanna work!!__ It has enough RAM, but vmem.c has only 615mb. Sounds lowkey strange.
> Cause found, fix not checked in Eden yet. RAM did not run out: the kernel allows 20000 memory blocks, and every 64 KB took two of them (615 MB / 64 KB * 2 = 19680). vmem.c now maps up to 1 MB at a time.
