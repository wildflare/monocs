# 10・11 章: センサーの値をブラウザで見せる（Linux の make と同じ書き方）
CFLAGS = -std=gnu17 -O2 -Wall
LDLIBS = -li2c -lm

weather: main.o bme280.o
	$(CC) -o $@ $^ $(LDLIBS)

main.o: main.c bme280.h
bme280.o: bme280.c bme280.h

clean:
	rm -f weather *.o
