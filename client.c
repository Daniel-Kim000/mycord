#include <stdbool.h>
#include <stdio.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <signal.h>
#include <ctype.h>
#include <stdint.h>

// mycord (or Danielcord) Edited by: Daniel Kim
//

/* notes from 12/5 lecture */

// when doing a write/read on a socket, expect to send/get one of these types of messages:
// outbound: just a write to a socket
//            type 0: login; just send the username and message type (0).
//            type 1: logout; a SIGTERM, SIGINT, (maybe SIGHUP), and EOF to logout. send a message type (1).
//            type 2: send; make sure the message is 1 to 1023 chars (1024th char is the null term.). 
// inbound: just a read on a socket
//	      type 10: message recieved: broadcast any message to all other clients. have a message type, username (who sent it?), the whole message, and a timestamp. convert a UNIX timestamp into a string (strftime in time.h) 
//	      	these can only come from users.
//            type 12: disconnect; only happens if you did something wrong or the server is going to close. e.g. send a message thats too big, unprintable ascii, illegal username, malformed message, 
//            	dont respond to the server in a certain amount of time. either way, end all communication on the socket. can also be done with !disconnect on the server
//            type 13: system messages: an inbound message from the server relating to announcements/user connects/disconnects.
//
// extras:
// a single packet is 1064 chars
// when doing something like !disconnect, it is your job to highlight the entire thing in red; you are just given a message struct
// a command like !help is sent privately to the client
// make sure that when you leave the server, there is a "Client sent logout." message
// make sure that a client can connect to a server on another machine. (like cse machine 15's client connecting to cse machine 14's server)
// make sure you can pipe input through the client. like: test.txt > ./client
	// this would just pring everything in test.txt to the server and exit (because theres a EOF)
// for the "never crashes" part, make sure the client can still work when spamming characters, sending a million characters over, spamming CTRL+C, etc.

// the whole idea of the TUI is to use the "/r" character
	// use a window buffer
	// if youre able to type without someone else's message messing up yours, its fine


typedef struct Settings {
    struct sockaddr_in server;
    bool quiet;
    int socket_fd;
    bool running;
    char username[32];
} settings_t;


static char* COLOR_RED = "\033[31m";
static char* COLOR_GRAY = "\033[90m";
static char* COLOR_RESET = "\033[0m";
static settings_t settings = {0};
int operations = 1; // a global variable that dictates whether or not the user can recieve/send messages. 1 = on, 0 = off
struct sigaction sigact;
int sockfd; 

typedef enum MessageType {
	LOGIN = 0,
	LOGOUT = 1,
	MESSAGE_SEND = 2,
	MESSAGE_RECV = 10,
	DISCONNECT = 12,
	SYSTEM = 13
} message_type_t;

typedef struct __attribute__((packed)) Message {
	unsigned int msg_type;
	unsigned int timestamp;
	char username[32];
	char message[1024];
} message_t;

void print_error(char* reason) { // prints to STDERR any errors
	fprintf(stderr, "Error: %s\n", reason);
}

void print_help() { // prints help (its in the name!)
	FILE* file = fopen("help.txt", "r"); // open help.txt
	
	if (file == NULL) {
		return; // help.txt does not exist
	}
	char* line = ""; // line that getline() will use
	size_t len = 0;
	ssize_t read; // length of a line, -1 means its at the end of a file
	while ((read = getline(&line, &len, file)) != -1) {
		fprintf(stdout, "%s\n", line); // print each line of help to stdout		
	}

	free(line); // free the line from getline()
	fclose(file); // close file stream to help
}

int is_flag(char* flag) { // checks if somerthing is a flag
	if (strcmp(flag, "--help") == 0 || strcmp(flag, "--port") == 0 || strcmp(flag, "--ip") == 0 || strcmp(flag, "--domain") == 0 || strcmp(flag, "--quiet") == 0) {
		return 1;
	}
	return 0;
}


int process_args(int argc, char *argv[]) { // processes args (its also in the name!)
    bool dom_used = false; // if a domain argument was used
    bool ip_used = false; // if a ip argument was used
    bool port_used = false; // if a port arg was used
    bool help_used = false; // if a help arg was used
    if (argc == 1) { // no args
    	print_error("Use --help to look at valid flags.");
	return -1;
    }
    for (int i = 1; i < argc; i++) {
	    //TODO: implement error checking on invalid ips and domains and ports
	if (is_flag(argv[i]) == 0) {
		print_error("Invalid flag.");
		return -1;
	}
    	if(strcmp(argv[i], "--help") == 0) {
		if (argc > 2) {
			print_error("help flags must not have any other flags next to them.");
			return -1;
		}
		if (help_used) {
			print_error("only one help flag.");
			return -1;
		}
		help_used = true;
	}
	else if (strcmp(argv[i], "--port") == 0) { // takes the arg right after this --port to assign as the actual port  	
		if (i + 1 < argc) {
			if (is_flag(argv[i+1])) {
				print_error("no flag after a flag.");
				return -1;
			}
			if (port_used) {
				print_error("only one port argument.");
				return -1;
			}
			settings.server.sin_port = (short unsigned int)atoi(argv[i+1]);
			i++; // increment by one since the next arg was "consumed"; // increment by one since the next arg was "consumed"
		//printf("%d\n", settings.server.sin_port);
			port_used = true;
		}
		else {
			print_error("--port requires a port number.");
			return -1;
		}
	}
	else if (strcmp(argv[i], "--ip") == 0) { // can only work if --domain is not in use
		if (dom_used) { // if the domain flag was already used as an argument, an ip argument cannot be used
			print_error("IP flag cannot be used with a domain flag.");
			return -1;
		}
		else if (ip_used) {
			print_error("only one IP flag.");
			return -1;
		}
		if (i + 1 < argc) {
			if (is_flag(argv[i+1])) {
				print_error("no flag after a flag.");
				return -1;		
			}
			if (inet_pton(AF_INET, argv[i+1], &(settings.server.sin_addr)) != 1) { // assign the ip to settings.server
				print_error("Error on IP parsing.");
				return -1;
			}
			i++;
			ip_used = true;
		//char addr[64];
		//inet_ntop(AF_INET, &(settings.server.sin_addr), addr, 64);
		//printf("%s\n", addr);
		}
		else {
			print_error("--ip requires an IP.");
			return -1;
		}
	}
	else if (strcmp(argv[i], "--domain") == 0) { // can only work if --ip is not in use; perform DNS resolution, using the first IP address
		if (ip_used) { // if the ip flag was already used as an argument, a domain argument cannot be used
			print_error("IP flag cannot be use with a domain flag.");
			return -1;
		}
		else if (dom_used) {
			print_error("only one domain flag.");
			return -1;
		}
		if (i + 1 < argc) {
			if (is_flag(argv[i+1])) {
				print_error("no flag after a flag.");
				return -1;		
			}
			struct hostent* host_info = gethostbyname(argv[i+1]); // DNS resolution
			if (host_info == NULL) {
				print_error("Failed DNS resolution.");
				return -1;
			}
			//printf("host name: %s\n", host_info->h_name);
			if (host_info->h_addrtype == AF_INET) { // check for IPv4 addresses
				struct in_addr* ipaddr = (struct in_addr*)host_info->h_addr_list[0]; // cast the first ip in the DNS resolution into an in_addr
				//printf("%s\n", inet_ntoa(*ipaddr));
				//settings.server.sin_addr = *ipaddr; // set the IPv4 address to the in_addr struct
				//printf("%s\n", inet_ntoa(settings.server.sin_addr));
				if (inet_pton(AF_INET, (char*)inet_ntoa(*ipaddr), &(settings.server.sin_addr)) != 1) { // assign the ip to settings.server
					print_error("Error on DNS to IP parsing.");
					return -1;
				}
				//printf("%s\n", inet_ntoa(settings.server.sin_addr));
			}
			i++;
			dom_used = true;
		}
		else {
			print_error("--domain requires a domain."); 
			return -1;
		}
	}
	else if (strcmp(argv[i], "--quiet") == 0) {
		settings.quiet = true;
	}
    }
    if (help_used) {
	    print_help(); // if the user just wants to print help, then print it and return out of client
	    return -1;
    }
    return 0;
}

int get_username() { // gets the username using popen and whoami or echo $USER
     FILE* output = popen("whoami", "r");
     if (output == NULL) return -1;
     char buffer[32]; 
     while (fgets(buffer, 32, output) != NULL) { // while loop to prevent short reads
     	//printf("%s\n", buffer);
	//printf("%s\n", settings.username);
     }
     // go through username and find the \n character and replace it with a null terminator
     char* result = strchr(buffer, '\n');
     if (result != NULL){
     	*result = '\0';
     }
     strncpy(settings.username, buffer, 32);
     if (strcmp(settings.username, "") == 0) return -1; // empty username

     int user_len = strlen(settings.username);
     int status = pclose(output);
     for (int i = 0; i < user_len; i++) { // check all chars of a username to make sure its valid ascii
     	if (isprint(settings.username[i])) {
		continue;
	}
	else {
		return -1; // if any non-valid ascii is found, return -1
	}
     }
     return 0;
}



void operations_handler(int signal) {
    	operations = 0; // stop recieving messages on the thread and stop all user input, send a logout message
}



// from highlighter.c
char* parse_line(char* text) {
	// parses an entire line for certain words to highlight and pre/postfix anything
	
	// parsing algorithm:
	  // want to find all instances of a desired word, even if theres multiple of them
	  // use strstr(line, settings->search_text) => returns a pointer to the first char of a string
	  // print each portion of the string that doesnt have the highlighted part to the output 
	  // for the highlighted part, make a new string that has the special text to make it highlighted and add the pre/postfix; print this to output
	  // continue to the end of the line, printing all non-highlighted parts and adding special characters and printing those parts
	
	// ex. case: search = "hello", line = "hello"
	  // hello at index 0, make a new string and add the color and prefix/postfix to hello, then print that string
	char* final_line[strlen(text)]; // the line that will be returned
	char* search_line = text; // a string that will be reduced every time the desired search text is found; e.g. hello world hello -> world hello (world is desired)
	char user[30];
       	strncpy(user, settings.username, 30);
	char search[31] = "@";
	strcat(search, user); // desired search text is now @username
	
	char* found = strstr(search_line, search); // substring that will be used in strstr() to find the first occurance of the search text
	int search_line_len = strlen(search_line);

	while (found != NULL) { // loop goes until found = strstr() returns NULL, which means that the desired text does not exist in the rest of search_line
		int found_len = strlen(found); 
		fprintf(stdout, "%.*s", search_line_len - found_len, search_line); // print everything before the desired text to output
		fprintf(stdout, "\a\033[31m%s\033[0m ", search); // print the highlighted name
		
		search_line = found + strlen(search);
		found = strstr(search_line, search); // move found to the next occurance of the desired text
		search_line_len = strlen(search_line);
	}
	// at this point, there was either no desired text or the rest of the string does not have desired text.
	// either way, print the search line which is the rest of the string
	fprintf(stdout, "%s\n", search_line);
}

void* receive_messages_thread(void* arg) {
    // while some condition(s) are true
        // read message from the server (ensure no short reads)
        // check the message type
            // for message types, print the message and do highlight parsing (if not quiet)
            // for system types, print the message in gray with username SYSTEM
            // for disconnect types, print the reason in red with username DISCONNECT and exit
            // for anything else, print an error
	    //
    // TODO: fix bug where connecting to a domain makes receiving messages a bit weird and not work
    while(operations) {	   
    message_t msg_buffer = {0}; // buffer for the socket read
    int total_read = 0; // total chars read in the read() call
	   while (total_read < sizeof(msg_buffer)) { // ensure a full read
	   	int curr_read = 0;
	   	curr_read = read(*(int*)arg, &msg_buffer - total_read, sizeof(msg_buffer) - total_read); // read a struct from the socket
		//printf("read %d bytes\n", curr_read);
	   	if (operations == 0) {
	   		break; // a SIGINT or SIGTERM must have been sent if operations = 0
	   	}
	   	if (curr_read == 0) continue; // if a read returns 0, try again
	   	if (curr_read == -1) { // read interrupt
	   		if (errno == EINTR) { 
				if (operations == 0) {
					//printf("signal sent to thread\n");
					break; // a SIGINT or SIGTERM must have been sent if operations = 0
				}
			else { // real error
		  		print_error("read() failed.");
				// TODO: might want to clean up and remove all threads here
				return NULL;
			     }
			}
		}
	   	total_read += curr_read; 
		//printf("total read: %d\n", total_read);

	   }
	   if (total_read == sizeof(msg_buffer)) { // read is fully done	   
	   	if (operations == 0) {
	   		break; // a SIGINT or SIGTERM must have been sent if operations = 0
	   	}
	   	msg_buffer.msg_type = ntohl(msg_buffer.msg_type);
		msg_buffer.timestamp = ntohl(msg_buffer.timestamp);
	   	//printf("message type: %d message: %s\n", msg_buffer.msg_type, msg_buffer.message);
			if (msg_buffer.msg_type == 10) { // MESSAGE_RECV
				time_t new_ts = (time_t) msg_buffer.timestamp; // turn timestamp into a time type
				struct tm *time_struct = localtime(&new_ts); // converts the seconds since Unix Epoch into a struct that can be used with strftime
				char time_buffer[20]; // buffer to put the correct time in (19 chars + 1 null term.)
				strftime(time_buffer, sizeof(time_buffer), "%Y-%m-%d %H:%M:%S", time_struct); // use strftime to turn it from a number to a formatted string
				
				fprintf(stdout, "[%s] %s: ", time_buffer, msg_buffer.username);
				if (settings.quiet == false) {
					parse_line(msg_buffer.message); // highlights all mentions and then prints
				}
				else {
					fprintf(stdout, "%s\n", msg_buffer.message); // prints without highlights
				}
			}
			else if (msg_buffer.msg_type == 12) { // DISCONNECT
				fprintf(stdout, "\033[31m[DISCONNECT] %s\033[0m\n", msg_buffer.message); // print the disconnect message in red
				// TODO: cleanup and exit the entire client
				//printf("raising sigterm from disconnect\n");
				printf("Enter any key to exit client.\n");
				raise(15); // raise a SIGTERM
				return NULL;
			}
			else if (msg_buffer.msg_type == 13) { // SYSTEM
				fprintf(stdout, "\033[90m[SYSTEM] %s\033[0m\n", msg_buffer.message); // print the system message in gray
 			}
			else { // message type not one of the above
				print_error("Invalid message type from server.");
				return NULL;
			}
			
	   	}
	   
    } // while operations end
    return NULL;  // SIGINT or SIGTERM was sent
}


int main(int argc, char *argv[]) {
    time_t time_int;

    // setup sigactions (ill-advised to use signal for this project, use sigaction with default (0) flags instead)
    //struct sigaction sigact;

    sigact.sa_handler = operations_handler;
    sigact.sa_flags = 0; // use sigaction with no flags
    sigaction(SIGINT, &sigact, NULL); // set third arg to NULL because there was no previous signal handler
    sigaction(SIGTERM, &sigact, NULL);


    // parse arguments
    //settings.server.sin_addr.s_addr = inet_aton("127.0.0.1"); // default ip
    inet_pton(AF_INET, "127.0.0.1", &(settings.server.sin_addr)); // default ip
    settings.server.sin_port = 8080; // default port
    settings.quiet = false; // default to pings on
    settings.server.sin_family = AF_INET;
    //char addr[64];
    //inet_ntop(AF_INET, &(settings.server.sin_addr), addr, 64);
    
    if (process_args(argc, argv) == -1) {
    	return -1;
    }
    // get username
    if (get_username() == -1) {
	print_error("make sure the username contains only printable ASCII.");
    	return -1;
    }
    // create socket
    sockfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sockfd == -1) {
	    print_error("Can't make a socket.");
	    return -1; // error on socket creation
    } 

    // connect to server
   
    settings.server.sin_port = htons(settings.server.sin_port);
    if (connect(sockfd, (const struct sockaddr*)&settings.server, sizeof(settings.server)) != 0) {
    	print_error("Can't connect to server.");
	return -1; // error on server connect
    }

    // create and send login message
    	// send a login message struct with the send() syscall
	// the login message must be sent over in network byte order
    message_t login_message = {0};
    message_type_t msg_type = LOGIN; // login = 0
    login_message.msg_type = msg_type;
    strncpy(login_message.username, settings.username, 32);

    
    login_message.msg_type = htonl(login_message.msg_type); // make sure everything is sent in network byte order
   // write(sockfd, &login_message, sizeof(login_message));
    if (write(sockfd, &login_message, sizeof(login_message)) <= 0) {
	print_error("Can't send a login message to the server.");
	return -1; // error on sending login
    }

    // create and start receive messages thread
	// go to multithreading slides
	// signal handlers should be for the other threads (like changing a do_work variable from 0 to 1 and vice versa)
    pthread_t t1;

    pthread_create(&t1, NULL, receive_messages_thread, &sockfd); // send the thread the memory address of the socket
	
    // while some condition(s) are true
        // read a line from STDIN
        // do some error checking (handle EOF, EINTR, etc.)
        // send message to the server
    
    // TODO: fix buffer overflow error. if 1024+ chars are sent over, they are added to the buffer for the next read. make sure this works very well.
    // current status: new getchar reading works fine, just need to think about maybe using calloc to put it on the heap and free and then calloc again to effectively "clean" the trash array
    while (operations) {
	message_t full_msg = {0};
	/* read a message from STDIN */
    	char buffer[1024]; // string to write to that will become the message sent to the socket
	char* trash = (char*)calloc(92233720, sizeof(char)); // a trash array of a really high size just in case the client sends a huge buffer; all sent message chars are sent here first
	if (trash == NULL) {
		print_error("calloc failed.");
		return -1;
	}
	int total_read = 0;
	int c;
	bool error_reached = false; // flag for if an error was reached
    	do {
		c = getchar(); // get individual characters from stdin
		if (c == EOF) { // if an EOF is sent, make sure to terminate
			operations = 0;
			break;
		}
		else if (c == -1) { // if there was an error on getchar()
			if (errno == EINTR) {
				if (operations == 0) break; // if there was a signal and operations = 0, then it must have been a SIGTERM or SIGINT
			}
			else {
				print_error("Error on STDIO read.");
				error_reached = true;
				break;
			}
		}
		trash[total_read] = (char)c; // add it to a "trash" buffer, just in case a buffer overflow is attempted
		total_read++; 
		
	} while (c != '\n'); // make this a do while just in case the very first char is a newline. if not, this will go until a newline is reached
	if (operations == 0) { // if the client is getting shut down
		free(trash);
		break;
	}
	if (error_reached) { // if there was some error
		free(trash);
		continue;
	}

	if (trash[0] == '\n') { // if the only thing sent was a newline 
		print_error("Cannot send a message of length 0.");
		free(trash);
		continue; // ignore this attempt at a message
	}
	int overflow_len = strlen(trash) - 1023;  // if an overflow is attempted, this will be more than 0 (at 1023 because of the newline on enter)
	if (overflow_len > 0) { // overflow was attempted, i.e. a message of more than 1023 chars was attempted to be sent
		print_error("Message of more than 1023 characters cannot be sent.");
		//printf("overflow len: %d\n", overflow_len);
		//printf("trash: %c\n", trash[1022]);
		free(trash);
		continue; // ignore message attempt
	}
	strncpy(buffer, trash, strlen(trash)); // copy to buffer however long the valid message is
	
     	char* result = strchr(buffer, '\n'); // when the user presses enter, a newline is added. this ends the text message, so we must find it and erase it
     	if (result != NULL){
     		*result = '\0'; // replace that newline with a null terminator
	}
	strncpy(full_msg.message, buffer, strlen(buffer)); // copy to the message struct

	bool ascii_fail = false; // will become true if invalid ascii is found
        for (int i = 0; i < strlen(full_msg.message); i++) { // check all chars of the message to make sure its valid ascii
     		if (isprint(full_msg.message[i])) {
			continue;
		}
		else {
			print_error("Message cannot have any invalid characters.");
			ascii_fail = true;
			break;
		}
     	}
	if (ascii_fail) {
		free(trash);
		continue; // ignore message attempt
	}
	
	/* write this message to the socket */
	full_msg.msg_type = htonl(2); // 2 is a message send 
	time_int = time(NULL); // get the time after the Unix Epoch
	full_msg.timestamp = (unsigned int)time_int;
	full_msg.timestamp = htonl(full_msg.timestamp); // get the timestamp ready to send
	strncpy(full_msg.username, settings.username, 32);

	if (write(sockfd, &full_msg, sizeof(full_msg)) <= 0) { // write to socket
		printf("Error on sending message %s \n", strerror(errno));
		free(trash);
		continue;
	}
	free(trash); // free the trash array for future use
    }// end of operation loop
      
    message_t logout_msg = {0};
    logout_msg.msg_type = htonl(1); // 1 is a logout request
    write(sockfd, &logout_msg, sizeof(logout_msg));

    // wait for the thread / clean up
    void *ret;
   
    pthread_join(t1, &ret); // make the thread t1 join back with the main thread
    // cleanup and return
    close(sockfd); // close file descriptor
    sockfd = -1;    
    
    printf("Logging out!\n");
    return 0;
}
