#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <syslog.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <stdio.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <linux/fs.h>

int run = 1;
const char* file_path = "/var/tmp/aesdsocketdata";

static void signal_handler (int signo)
{
  if (signo == SIGINT || signo == SIGTERM) {
    syslog(LOG_INFO, "Caught signal, exiting");
    run = 0;
  }
}

void echo_file(int sd)
{
  FILE* f = fopen(file_path, "r");
  if (f == NULL) {
    syslog(LOG_ERR, "fopen failed, %s", strerror(errno));
    run = 0;
    return;
  }

  char* buf[1000];
  size_t size = sizeof(*buf);
  while (1) {
    size_t len = fread(buf, 1, size, f);
    if (len == 0)
      break;
    
    ssize_t status = send(sd, buf, len, 0);
    if (status < 0) {
      syslog(LOG_ERR, "Send failed, %s", strerror(errno));
      run = 0;
      break;
    }
  };
  
  if (fclose(f) != 0) {
    syslog(LOG_ERR, "fclose failed, %s", strerror(errno));
    run = 0;
  }
}

void full_line(int sd, char* line, size_t line_len)
{
  int fd = open(file_path, O_WRONLY | O_APPEND | O_CREAT, 0644);
  if (fd < 0) {
    syslog(LOG_ERR, "Open failed, %s", strerror(errno));
    run = 0;
  }

  ssize_t status = write(fd, line, line_len);
  if (status < 0) {
    syslog(LOG_ERR, "Write failed, %s", strerror(errno));
    run = 0;
  }
  if (status < line_len) {
    syslog(LOG_ERR, "Incomplete write");
    run = 0;
  }
  close(fd);
  echo_file(sd);
}

void serve(int sd)
{
  const size_t min_size = 10000;

  char* line = 0;
  size_t line_size = 0;
  size_t line_len = 0;

  while (run) {
    size_t len = line_size -line_len;
    if (len < min_size) {
      line_size += min_size;
      line = (char*)realloc(line, line_size);
      if (line == 0) {
	syslog(LOG_ERR, "Out of memory");
	run = 0;
	break;
      }
    }
	
    char* buf = line + line_len;
    len = line_size -line_len;
    ssize_t rec_count = recv(sd, buf, len, 0);
    if (rec_count == 0) {
      break;
    }
    if (rec_count < 0) {
      run = 0;
      break;
    }
    
    char* curr = line;
    char* prev = curr;
    char* last = buf + rec_count;
    for (; curr < last; curr++) {
      if (*curr == '\n') {
	full_line(sd, prev, curr - prev + 1);
	prev = curr + 1;
      }
    }

    char* old_line = line;
    line_len = last - prev;
    line_size = line_len +  min_size;
    line = (char*)malloc(line_size);
    if (line == 0) {
      syslog(LOG_ERR, "Out of memory");
      run = 0;
      break;
    }
    memcpy(line, old_line, line_len);
    free(old_line);
  }
  free(line);
  close(sd);
}

int daemonize(int keep_fd)
{
  pid_t pid = fork();
  if (pid < 0) {
    syslog(LOG_ERR, "Fork failed, %s", strerror(errno));
    close(keep_fd);
    return -1;
  } else if (pid != 0) {
    close(keep_fd);
    return 0;
  }
  
  if (setsid() < 0) {
    syslog(LOG_ERR, "setsid failed, %s", strerror(errno));
    close(keep_fd);
    return -1;
  }    

  if (chdir("/") < 0) {
    syslog(LOG_ERR, "chdir failed, %s", strerror(errno));
    close(keep_fd);
    return -1;
  }    

  for (int i = 0; i < 1024; i++) {
    if (i != keep_fd) {
      close(i);
    }
  }

  int devnull = open("/dev/null", O_RDWR);
  if (devnull >= 0) {
    dup2(devnull, STDIN_FILENO);
    dup2(devnull, STDOUT_FILENO);
    dup2(devnull, STDERR_FILENO);
    if (devnull > 2) {
      close(devnull);
    }
  }

  return 1;
}

int main(int argc, char *argv[])
{
  int daemon = 0;
  int opt;
  while ((opt = getopt(argc, argv, "d")) != -1) {
    switch (opt) {
    case 'd':
      daemon = 1;
      break;
    }
  }
  
  openlog(NULL, 0, LOG_USER);

  struct sigaction sa;
  memset(&sa, 0, sizeof(struct sigaction));
  sa.sa_handler = signal_handler;
  if (sigaction(SIGINT, &sa, NULL)) {
    syslog(LOG_ERR, "Cannot handle SIGINT!");
    return -1;
  }
  if (sigaction(SIGTERM, &sa, NULL)) {
    syslog(LOG_ERR, "Cannot handle SIGTERM!");
    return -1;
  }
 
  int lsd = socket(AF_INET, SOCK_STREAM, 0);
  if (lsd < 0) {
    syslog(LOG_ERR, "Socket create failed, %s", strerror(errno));
    return -1;
  }

  struct sockaddr_in my_addr;
  memset(&my_addr, 0, sizeof(my_addr));
  my_addr.sin_family = AF_INET;
  my_addr.sin_port = htons(9000);
  my_addr.sin_addr.s_addr = htonl(INADDR_ANY);
  int status =  bind(lsd, (struct sockaddr *)&my_addr, sizeof(my_addr));
  if (status < 0) {
    syslog(LOG_ERR, "Bind failed, %s", strerror(errno));
    close(lsd);
    return -1;
  }
  
  status = listen(lsd, 5);
  if (status < 0) {
    syslog(LOG_ERR, "Listen failed, %s", strerror(errno));
    close(lsd);
    return -1;
  }

  if (daemon) {
    status = daemonize(lsd);
    if (status <= 0)
      return status;
  }
  
  while (run) {
    struct sockaddr_in peer_addr;
    socklen_t peer_len = sizeof(peer_addr);
    memset(&peer_addr, 0, sizeof(peer_addr));
    int asd = accept(lsd,  (struct sockaddr *)&peer_addr, &peer_len);
    if (asd < 0) {
      syslog(LOG_ERR, "Accept failed, %s", strerror(errno));
      break;
    }

    char str[INET_ADDRSTRLEN];
    if (inet_ntop(AF_INET, &peer_addr.sin_addr,
		  str, INET_ADDRSTRLEN) == NULL) {
      syslog(LOG_ERR, "inet_ntop failed, %s", strerror(errno));
      close(asd);
      break;
    }
    syslog(LOG_INFO, "Accepted connection from %s", str);
  
    serve(asd);

    if (run)
      syslog(LOG_INFO, "Closed connection from %s", str);
  }

  close(lsd);
  remove(file_path);
  return 0;
}
