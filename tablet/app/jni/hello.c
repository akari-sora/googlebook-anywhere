#include <stdio.h>
#include <unistd.h>
int main(void){ printf("hello uid=%d pid=%d\n", getuid(), getpid()); return 0; }
