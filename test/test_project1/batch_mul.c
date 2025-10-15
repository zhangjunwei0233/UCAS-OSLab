#include <kernel.h>
#include <batch.h>


int main(void)
{
    int input = batch_get_input();
    int result = input * 3;

    return result;
}
