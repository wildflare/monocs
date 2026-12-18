# Chapters 10 and 11: showing sensor readings in a browser (written the same way as for Linux's make)
CFLAGS = -std=gnu17 -O2 -Wall
LDLIBS = -li2c -lm

weather: main.o bme280.o
	$(CC) -o $@ $^ $(LDLIBS)

main.o: main.c bme280.h
bme280.o: bme280.c bme280.h

clean:
	rm -f weather *.o
