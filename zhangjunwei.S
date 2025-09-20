
.global main
main:

// Constants
.equ RESULT_ADDR, 0x50001000

    // Program 1: Sum from 1 to 50 and store at specific address
    li t0, 1            // counter
    li t1, 50           // limit
    li t2, 0            // sum accumulator

sum_loop:
    add t2, t2, t0      // sum += counter
    addi t0, t0, 1      // counter++
    ble t0, t1, sum_loop // if counter <= 50, continue

    // Store result at specific address using 'la'
    la t3, RESULT_ADDR  // load address into t3
    sw t2, 0(t3)        // store sum at address

    // Program 2: Check prime numbers from 1 to 200
    li s0, 1            // current number to check
    li s1, 200          // limit

prime_loop:
    mv a0, s0           // pass number as argument
    jal is_prime        // call prime function

    addi s0, s0, 1      // next number
    ble s0, s1, prime_loop // if number <= 200, continue

    // Exit
    li a7, 93           // exit syscall
    li a0, 0            // exit code
    ecall

// Function: is_prime(n) - returns 1 if prime, 0 if not
// Input: a0 = number to check
// Output: a0 = 1 (prime) or 0 (not prime)
is_prime:
    li t0, 2            // divisor
    li a1, 1            // assume prime (return value)

    // Handle edge cases
    li t1, 2
    blt a0, t1, not_prime // if n < 2, not prime
    beq a0, t1, prime_done // if n == 2, is prime

    // Check if even
    andi t1, a0, 1
    beqz t1, not_prime  // if even (and != 2), not prime

    // Check odd divisors from 3 to sqrt(n)
    li t0, 3

divisor_loop:
    mul t2, t0, t0      // t2 = divisor^2
    bgt t2, a0, prime_done // if divisor^2 > n^2, done (prime)

    rem t2, a0, t0      // remainder = n % divisor
    beqz t2, not_prime  // if remainder == 0, not prime

    addi t0, t0, 2      // next odd divisor
    j divisor_loop

not_prime:
    li a1, 0            // not prime

prime_done:
    mv a0, a1           // return result
    ret







    
