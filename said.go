package main

// What the at menu says when something fails (FZTA-30). The reader is the person at
// the screen, so a failure is said in this program's words, about what they were
// doing: "lights: can't reach home-hub". What failed underneath (a Go error, another
// program's output, an HTTP answer, a process ID) is for the log, where it goes in
// full with the failure (failure_log.go); it never reaches the screen.
//
// So an error this program makes is a *failure, built by fail or failf, and the
// screen shows onScreen(err): the failures' own words along the chain, and nothing
// else. An error with no failure on its chain says nothing on screen, so another
// program's text can't reach it however it is passed along. TestScreenTextIsOnlyOurs
// keeps errors.New, fmt.Errorf and err.Error() out of the rest of the program.

import (
	"errors"
	"fmt"
	"net/http"
	"strings"

	authclient "forgejo.romaine.life/romaine-life/auth-client"
)

// failure is an error as the person at the screen reads it: said, in this program's
// words, and cause, what failed under it, which only the log gets.
type failure struct {
	said  string
	cause error
	// own: said is a program's own message to the person (a quick pick's output, a
	// folder program's complaint), and cause only its exit; the screen shows it as
	// the whole message, without pointing at the log.
	own bool
}

// Error is the whole failure, for the log: what it says, then its cause.
func (f *failure) Error() string {
	if f.cause == nil {
		return f.said
	}
	return f.said + ": " + f.cause.Error()
}

func (f *failure) Unwrap() error { return f.cause }

// fail is a failure said in this program's words, with what failed under it (nil
// for nothing).
func fail(said string, cause error) error {
	return &failure{said: said, cause: cause}
}

// failf is a failure said in this program's words, with nothing under it. Its
// arguments are names, folders and values, never an error.
func failf(format string, args ...any) error {
	return &failure{said: fmt.Sprintf(format, args...)}
}

// told is a failure a program said itself: text is its own message to the person,
// cause its exit.
func told(text string, cause error) error {
	return &failure{said: text, cause: cause, own: true}
}

// inFull is the whole failure, its cause included: for the log and the quick pick's
// full-output file, never the screen.
func inFull(err error) string {
	return err.Error()
}

// detailf is what failed under a failure, for the log only: a cause no Go error
// carries (an HRESULT, a process ID). It is never said on screen.
func detailf(format string, args ...any) error {
	return fmt.Errorf(format, args...)
}

// ranFailed is the cause when a program run underneath failed: its name, its error,
// and what it printed, for the log.
func ranFailed(program string, err error, output []byte) error {
	if text := strings.TrimSpace(string(output)); text != "" {
		return fmt.Errorf("%s: %w: %s", program, err, text)
	}
	return fmt.Errorf("%s: %w", program, err)
}

// answered is the failure when a service answers an HTTP request with an error,
// said as what the answer means for the person: its status and body go to the log.
func answered(service string, status int, body []byte) error {
	var said string
	switch {
	case status == http.StatusUnauthorized || status == http.StatusForbidden:
		said = service + " refused this PC's sign-in"
	case status == http.StatusNotFound:
		said = service + " doesn't have it"
	case status == http.StatusTooManyRequests:
		said = service + " is busy; try again in a minute"
	case status >= 500:
		said = service + " is down or restarting; try again in a minute"
	default:
		said = service + " turned the request down"
	}
	cause := fmt.Errorf("HTTP %d %s", status, http.StatusText(status))
	if text := strings.TrimSpace(string(body)); text != "" {
		cause = fmt.Errorf("%w: %s", cause, text)
	}
	return fail(said, cause)
}

// signInFailed is the failure when this PC can't sign in to service with its
// machine key (auth-client), said as what went wrong for the person; auth-client's
// own account of it goes to the log.
func signInFailed(service string, err error) error {
	said := "this PC couldn't sign in to " + service
	var auth *authclient.AuthError
	if errors.As(err, &auth) {
		switch auth.Kind {
		case "unreachable", "timeout":
			said += ": the sign-in service didn't answer"
		case "refused":
			said += ": the sign-in service turned this PC down"
		case "key":
			said += ": this PC's key is locked or missing"
		case "unregistered":
			said += ": this PC isn't enrolled"
		}
	}
	return fail(said, err)
}

// logPointer ends a screen message whose detail is only in the log, naming the
// log's file.
const logPointer = " (more in " + failureLogName + ")"

// onScreen is the text the screen shows for err: what each failure along its chain
// says, outermost first, joined as one sentence runs into its reason. Anything else
// on the chain stays in the log, which the text points to when something was left
// out. Every caller says what failed (fail, saidOr), so an error with no failure on
// its chain is only a fault here: it is said as nothing more than a failure.
func onScreen(err error) string {
	var parts []string
	dropped := false
	for e := err; e != nil; e = errors.Unwrap(e) {
		f, ok := e.(*failure)
		if !ok {
			continue
		}
		if f.said != "" && (len(parts) == 0 || parts[len(parts)-1] != f.said) {
			parts = append(parts, f.said)
		}
		if f.own {
			// A program's own message is the whole of what it says.
			dropped = false
			break
		}
		dropped = f.cause != nil && !isFailure(f.cause)
	}
	if len(parts) == 0 {
		parts, dropped = []string{"something failed"}, err != nil
	}
	text := strings.Join(parts, ": ")
	if dropped {
		text += logPointer
	}
	return text
}

// isFailure says whether err is itself a failure (not merely wrapping one).
func isFailure(err error) bool {
	_, ok := err.(*failure)
	return ok
}

// saidOr is err with otherwise said for it when nothing on its chain is: a built-in's
// own failure keeps its words, and anything else is said as otherwise.
func saidOr(err error, otherwise string) error {
	var f *failure
	if errors.As(err, &f) {
		return err
	}
	return fail(otherwise, err)
}
