.PHONY: default application receipt quick slow

default:
	@printf 'default target ran\n' > unwanted

application: app

app: main.c
	$(CC) $(CFLAGS) -std=c11 -Wall -Wextra -Werror main.c -o app

receipt:
	@printf '%s\n' 'explicit second target' > receipt.txt

quick: app
	@./app

slow:
	@touch test.started
	@sleep 30
	@touch test.finished
