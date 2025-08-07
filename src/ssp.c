#include <asm-generic/errno-base.h>
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

struct proc_info {
  pid_t pid;
  int ssp_id;
  int status;
  char name[100];
  bool reaped;
};

// will need to updated size of array at runtime with malloc
struct proc_info created_proc[4096];
struct proc_info Grace_FieldHouse[4096];
int CURRENT_PROC = 0;
int CURRENT_OPRHAN = 0;

void check(int ret, const char *message) {

  if (ret != -1) {
    // printf("apparently this went well : %s with return value %d\n", message,
    // ret);
    return;
  }
  int error = errno;
  perror(message);
  exit(error);
}

//BASICALLY I NEED TO CHECK BOTH HERE AND IN MY GET STATUS IF A PROCESS HAS BEEN REAPED
//IF THEY HAVE BEEN, THEN DONT CALL WAIT BECAUSE I WILL GET ECHILD RETURN VALUE (MAYBE JUST CHECK IF I AM GETTING ECHILD ERROR?)
//POINT IS IF I HAVE ALREADY REAPED THAT PROCESS, THEN DONT DO IT AGAIN
//I ALSO NEED TO MAKE SURE THAT IF IN THE SIGNAL HANDLER I AM REAPING CHILDREN, I NEED TO SET THEIR STATUSES ACCORDINGLY 
//SO I NEED TO FIGURE OUT ITS INDEX -> CHECK WHICH PROCESS IN MY ARRAY HAS A PID THAT MATCHES THE ONE I RETURN
void handle_signal(int signum) {
  if (signum != SIGCHLD) {
    printf("Ignoring signal %d\n", signum);
  }

  int wstatus;
  pid_t wait_pid;

  while ((wait_pid = waitpid(-1, &wstatus, WNOHANG)) > 0) {

      //this will go through all my created proc and find the one that was reaped
      //it will then set its status to the exit status since wait has now been called

      bool found_in_create = false;
      for (int proc = 0; created_proc[proc].status != -2; proc++){
        if (created_proc[proc].pid == wait_pid && created_proc[proc].reaped == false){
          created_proc[proc].reaped = true;
          found_in_create = true;

          if (WIFEXITED(wstatus)) {
            // gets exit status on successfully exit
            int exit_status = WEXITSTATUS(wstatus); // Get exit status
            created_proc[proc].status = exit_status;

          }
          //did not exit normally, must set 
          else if WIFSIGNALED(wstatus){
              // gets exit status on successfully exit
              int term_status = WTERMSIG(wstatus); // Get exit status
              created_proc[proc].status = term_status + 128;
          }
        }
      }

      if (found_in_create) //dont need to add to orphans
        continue;
    
      //setting orphan pid to the pid of the reaped child
      Grace_FieldHouse[CURRENT_OPRHAN].pid = wait_pid;
      //will probably have to change to proper get status

      if (WIFEXITED(wstatus)) {
        // gets exit status on successfully exit
        int exit_status = WEXITSTATUS(wstatus); // Get exit status
        Grace_FieldHouse[CURRENT_OPRHAN].status = exit_status;

      }
      //did not exit normally, must set 
      else if WIFSIGNALED(wstatus){
          // gets exit status on successfully exit
          int term_status = WTERMSIG(wstatus); // Get exit status
          Grace_FieldHouse[CURRENT_OPRHAN].status = term_status + 128;
      }
      //setting name of orphan
      strcpy(Grace_FieldHouse[CURRENT_OPRHAN].name, "<unknown>");

      //updating so that i am not just overwriting the same child
      CURRENT_OPRHAN++;
    }

  //check for error (dont care about echild since that is to be expected if i reap the same child twice)
  if (wait_pid == -1 && errno != ECHILD) {
    int err = errno;
    perror("wait_pid");
    exit(err);
  }

}

void ssp_init() {
  for (int i = 0; i < 4096; i++) {
    created_proc[i].pid = -2;
    created_proc[i].ssp_id = -2;
    created_proc[i].status = -2;
    created_proc[i].reaped = false;
  }

  for (int j = 0; j < 4096; j++) {
    Grace_FieldHouse[j].pid = -2;
    Grace_FieldHouse[j].ssp_id = -2;
    Grace_FieldHouse[j].status = -2;
  }

  prctl(PR_SET_CHILD_SUBREAPER, 1);
  struct sigaction sa = {0};

  // Set up the signal handler for SIGINT (Ctrl+C)
  sa.sa_handler = handle_signal;  // Assign your signal handler function
  sigemptyset(&sa.sa_mask);           // No other signals are blocked
  sa.sa_flags = SA_RESTART;                 

  // Register the signal handler for SIGINT (Ctrl+C)
  if (sigaction(SIGCHLD, &sa, NULL) == -1) {
      perror("sigaction");
      exit(errno);
  }
}

// basically this boy creates a new process
int ssp_create(char *const *argv, int fd0, int fd1, int fd2) {

  pid_t pid = fork();
  check(pid, "fork");

  if (pid > 0) { // parent function
    created_proc[CURRENT_PROC].ssp_id = CURRENT_PROC;
    created_proc[CURRENT_PROC].pid = pid;
    created_proc[CURRENT_PROC].status = -1;
    strcpy(created_proc[CURRENT_PROC].name, argv[0]);
    CURRENT_PROC++;

    return created_proc[CURRENT_PROC - 1].ssp_id;
  } else { // child

    // dup read end of pipe into fd0
    if (dup2(fd0, 0) < 0 || dup2(fd1, 1) < 0 || dup2(fd2, 2) < 0) {
      perror("failed dup2 call");
      int error = errno;
      exit(error);
    }

    struct dirent *read_dir;
    char filepath[4096];
    char pid_str[4096];
    pid_t pid = getpid();

    /// proc/<pid>/fd
    strcpy(filepath, "/proc/");
    sprintf(pid_str, "%d", pid);
    strcat(filepath, pid_str);
    strcat(filepath, "/fd");

    int dir_fd = open(filepath, O_RDONLY | O_DIRECTORY);
    check(dir_fd, "dir_fd");

    DIR *dir_ptr = fdopendir(dir_fd);
    if (dir_ptr == NULL) {
      perror("fdopendir failed");
      close(dir_fd); // Don't forget to close the file descriptor if fdopendir
                     // fails
      exit(EXIT_FAILURE);
    }

    while (1) {
        errno = 0;
        read_dir = readdir(dir_ptr);
        if (read_dir == NULL) {
            // At this point we don't know if we're done or if there's an error.
            if (errno == 0) {
                break;
            }
            else {
                perror("gahhh");
                exit(errno);
            }
        }
        else{
            if (read_dir->d_type == DT_LNK && atoi(read_dir->d_name) != dir_fd && atoi(read_dir->d_name) > 2) {
                //gets file descriptor and closes it
                int fd = atoi(read_dir->d_name);
                int closed = close(fd);
                check(closed, "closed subdir");
            }
        }
    }

    check(closedir(dir_ptr), "close dir_ptr");

    // child process will now be controlled by the argv[0] cmd
    int status_code = execvp(argv[0], argv);

    // exit if unable to run new proc
    if (status_code == -1) {
      int error = errno;
      exit(error);
    }
  }

  return 0;
}

/*You should return the current status of the process referred to by ssp_id
 * without blocking.*/
int ssp_get_status(int ssp_id) {

  //HINT WNHOHANG!!!!!!!!!!
  pid_t pid = created_proc[ssp_id].pid;

  if (created_proc[ssp_id].reaped)
    return created_proc[ssp_id].status;

  int wstatus;
  pid_t current_stat = waitpid(pid, &wstatus, WNOHANG);

  if (current_stat > 0){ //something changed
      // checks if the child exited normally
    if (WIFEXITED(wstatus)) {
      // gets exit status on successfully exit
      int exit_status = WEXITSTATUS(wstatus); // Get exit status
      created_proc[ssp_id].status = exit_status;

    }
    //did not exit normally, must set 
    else if WIFSIGNALED(wstatus){
        // gets exit status on successfully exit
        int term_status = WTERMSIG(wstatus); // Get exit status
        created_proc[ssp_id].status = term_status + 128;
    }
  }

  return created_proc[ssp_id].status;
}

/*You should send a signal signum to the process referred to by ssp_id.
If the process is no longer running, you should not return an error and instead
do nothing.*/
void ssp_send_signal(int ssp_id, int signum) {

  pid_t pid = created_proc[ssp_id].pid;

  if (kill(pid, signum) == -1) {
    perror("Failed to send signal");
    int error = errno;
    exit(error);
  }

  created_proc[ssp_id].status = signum + 128;
}

/*This function should block and only return when all processes created through
ssp_create terminate. As a sanity check, all processes should have a status
between 0 and 255 after this call completes.*/
void ssp_wait() {

  int proc_idx = 0;
  while (created_proc[proc_idx].ssp_id != -2) {

    if (created_proc[proc_idx].reaped){
      proc_idx++;
      continue;
    }

    // checks if status of each proc is still running
    int wstatus;
    waitpid(created_proc[proc_idx].pid, &wstatus, 0);

    // checks if the child exited normally
    if (WIFEXITED(wstatus)) {
      // gets exit status on successfully exit
      int exit_status = WEXITSTATUS(wstatus); // Get exit status
      created_proc[proc_idx].status = exit_status;

    }
    //did not exit normally, must set 
    else if WIFSIGNALED(wstatus){
        // gets exit status on successfully exit
        int term_status = WTERMSIG(wstatus); // Get exit status
        created_proc[proc_idx].status = term_status + 128;
    }

    proc_idx++;
  }
}

void ssp_print() {

  int max_name_length = 0;
  int i = 0;
  while (created_proc[i].status != -2) {

    int name_length = strlen(created_proc[i].name);
    if (name_length > max_name_length) {
      max_name_length = name_length;
    }
    i++;
  }

  int j = 0;
  while (Grace_FieldHouse[j].status != -2) {
    int name_length = strlen(Grace_FieldHouse[j].name);
    if (name_length > max_name_length) {
      max_name_length = name_length;
    }
    j++;
  }

  // Print the header
  printf("%7s %-*s %s\n", "PID", max_name_length, "CMD", "STATUS");

  int index = 0;
  while (created_proc[index].status != -2 && index < 4096) {


    if (max_name_length < 3){
        max_name_length += (3 - strlen(created_proc[index].name));
    }
    printf("%7d %-*s %d\n", created_proc[index].pid, max_name_length,
           created_proc[index].name, created_proc[index].status);
    index++;
  }


  int orphan = 0;
  while (Grace_FieldHouse[orphan].status != -2 && orphan < 4096) {

    printf("%7d %-*s %d\n", Grace_FieldHouse[orphan].pid, max_name_length,
           Grace_FieldHouse[orphan].name, Grace_FieldHouse[orphan].status);
    orphan++;
  }
}
