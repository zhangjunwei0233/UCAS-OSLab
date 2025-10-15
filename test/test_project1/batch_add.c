#include <kernel.h>
#include <batch.h>


int main(void)
{
    int input = batch_get_input();
    int result = input + 10;
    return result;
}
